#include "ExportFormat.h"
#include "RecordingInput.h"
#include "SampleLibrary.h"
#include "ProjectHistory.h"
#include "TrackMonitoring.h"
#include "Commands.h"
#include "PluginManagement.h"
#include "AiPlayers.h"
#include "AraEdits.h"
#include "RealtimeLatencyProbe.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "ParallelRacks.h"
#include "AudioTransients.h"
#include "DrumRack.h"
#include "BuiltinDynamics.h"
#include "BuiltinSynth.h"
#include "BuiltinMultisample.h"
#include "BuiltinDrumSynth.h"
#include "BuiltinEPiano.h"
#include "BuiltinOrgan.h"
#include "BuiltinPhysMod.h"
#include "BuiltinGranular.h"
#include "PitchTune.h"
#include "BuiltinAnalysis.h"
#include "BuiltinContinuity.h"
#include "Articulations.h"
#include "AudioDevices.h"
#include "AudioDriverProbe.h"
#include "ProjectRecovery.h"
#include "PluginIsolation.h"
#include "RemotePluginInstance.h"
#include "RemotePluginRecovery.h"
#include "AutomationModes.h"
#include "MidiMapping.h"
#include "MidiControllers.h"
#include "TrackFolders.h"
#include "VcaControls.h"
#include "MidiTools.h"
#include "LogicalEditor.h"
#include "Arpeggiator.h"
#include "ChordPads.h"
#include "FollowActions.h"
#include "SampleEditor.h"
#include <cmath>

// The pinned engine uses this same drain in its own project loader; its public
// headers do not declare the function (defined in ExternalPlugin.cpp).
namespace tracktion::inline engine { void deleteQueuedPlugins(); }

namespace afm {
using namespace juce;

var object(std::initializer_list<std::pair<Identifier, var>> fields) {
    auto* o = new DynamicObject();
    for (const auto& [key, value] : fields) o->setProperty(key, value);
    return var(o);
}
void require(bool ok, const String& why) {
    if (!ok) throw std::runtime_error(why.toStdString());
}
class DeviceBehaviour final : public te::EngineBehaviour {
public:
    explicit DeviceBehaviour(bool useAudio) : audio(useAudio) {}
    bool autoInitialiseDeviceManager() override { return audio; }
    bool shouldLoadPlugin(te::ExternalPlugin& plugin) override {
        return !isPluginBlocked(plugin) && te::EngineBehaviour::shouldLoadPlugin(plugin);
    }
    juce::PluginDescription decoratePluginCreationDescription(te::ExternalPlugin& plugin, const juce::PluginDescription& desc) override {
        return isolatedCreationDescription(plugin, desc);
    }
    bool canBatchExternalPlugin(te::ExternalPlugin& plugin) override {
        return remotePlugin::canBatchTrackPlugin(plugin.getAudioPluginInstance());
    }
    size_t getExternalPluginChainLimit() const override { return remotePlugin::maxTrackBatch; }
    bool processExternalPluginChain(te::ExternalPlugin* const* chain, size_t count, const te::PluginRenderContext& context) override {
        return remotePlugin::processTrackChain(chain, count, context);
    }
    void beginAudioBlock(double rate, int frames) override { remotePlugin::beginBlock(rate, frames); }
    std::shared_ptr<void> createExternalPluginCallContext(te::ExternalPlugin& plugin) override { return createNativePluginCallContext(plugin); }
    void* enterExternalPluginCall(void* context) noexcept override { return enterNativePluginCall(context); }
    void leaveExternalPluginCall(void* previous) noexcept override { leaveNativePluginCall(previous); }
    std::function<void(te::ExternalPlugin&)> onExternalPluginCreated;
    void doAdditionalInitialisation(te::ExternalPlugin& plugin) override {
        if (onExternalPluginCreated) onExternalPluginCreated(plugin);
    }
    SpinLock midiHandlerLock;
    std::function<bool(te::MidiInputDevice&, const MidiMessage&)> onMidiInput;
    void setMidiHandler(std::function<bool(te::MidiInputDevice&, const MidiMessage&)> handler) {
        const SpinLock::ScopedLockType guard(midiHandlerLock);
        onMidiInput = std::move(handler);
    }
    bool consumeIncomingMidiMessage(te::MidiInputDevice& device, const MidiMessage& message) override {
        const SpinLock::ScopedLockType guard(midiHandlerLock);
        return onMidiInput && onMidiInput(device, message);
    }
    // The bridge and MIDI API consistently use quarter notes, including in 6/8.
    bool lengthOfOneBeatDependsOnTimeSignature() override { return false; }
    bool shouldProcessAuxSendWhenTrackIsMuted(te::AuxSendPlugin&) override { return false; }
    bool requiresBeatBasedMidiPlayback(const te::MidiClip& clip) override { return hasArticulationMap(clip); }
    MidiMessageSequence createPlaybackMidiSequence(const te::MidiList& list, te::MidiClip& clip,
        te::MidiList::TimeBase timeBase, bool mpe) override {
        auto sequence = midiToolsPlayback(list, clip, timeBase, mpe);
        if (timeBase == te::MidiList::TimeBase::beatsRaw && hasArticulationMap(clip))
            return articulationPlayback(std::move(sequence), list, clip);
        return sequence;
    }
    void prepareLauncherBlock(te::Edit& edit, te::ProcessState& ps, juce::Range<int64_t> range, bool forRendering) override {
        prepareFollowLauncherBlock(edit, ps, range, forRendering);
    }
    bool shouldRenderClipSlots(const te::Edit& edit) const override {
        return shouldRenderSceneSlots(edit);
    }
private:
    bool audio;
};

class SettingsStorage final : public te::PropertyStorage {
public:
    explicit SettingsStorage(File directory) : PropertyStorage("AIForMusic"), folder(directory) {
        if (folder == File()) {
            const auto overridePath = SystemStats::getEnvironmentVariable("AFM_SETTINGS_DIR", {}).trim();
            if (overridePath.isNotEmpty()) folder = File::getCurrentWorkingDirectory().getChildFile(overridePath);
        }
        // Never hand a test/hosted device saved by an older build to the GUI engine.
        if (auto xml = getXmlProperty(te::SettingID::audio_device_setup);
            xml && (xml->getStringAttribute("deviceType") == "Hosted Device"
                || xml->getStringAttribute("audioOutputDeviceName") == "Hosted Device"))
            removeProperty(te::SettingID::audio_device_setup);
        if (auto xml = getXmlProperty(te::SettingID::audio_device_setup);
            xml && xml->getStringAttribute("deviceType") == "ASIO") {
            auto probes = getAppPrefsFolder().getChildFile("DriverProbes");
            const auto error = probes.createDirectory().wasOk() ? preflightAsio(probes, *xml) : "Cannot prepare ASIO probe directory";
            if (error.isNotEmpty()) {
                XmlElement fallback("DEVICESETUP");
                fallback.setAttribute("deviceType", "Windows Audio");
                setXmlProperty(te::SettingID::audio_device_setup, fallback);
                getPropertiesFile().setValue("AFM_AUDIO_ERROR", "Saved ASIO driver could not open: " + error + "; using WASAPI shared");
            }
        }
    }
    File getAppPrefsFolder() override {
        if (folder == File()) return PropertyStorage::getAppPrefsFolder();
        require(folder.createDirectory().wasOk(), "Cannot create settings directory: " + folder.getFullPathName());
        return folder;
    }
    void flushSettingsToDisk() override { getPropertiesFile().saveIfNeeded(); }
private:
    File folder;
};
class EditorWindow final : public DocumentWindow {
public:
    EditorWindow(te::Plugin::WindowState& state, AudioPluginInstance& instance)
        : DocumentWindow(state.plugin.getName(), Colour(0xff191c26), closeButton), owner(state) {
        setUsingNativeTitleBar(true);
        auto* editor = instance.createEditorAndMakeActive();
        if (!editor) editor = new GenericAudioProcessorEditor(instance);
        setContentOwned(editor, true);
        setResizable(editor->isResizable(), false);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }
    void closeButtonPressed() override {
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(&owner.plugin)) {
            refreshPluginIsolationCache(*external);
            if (!external->edit.getTransport().isRecording()) {
                if (auto old = external->state.getChildWithName("AFM_NATIVE_PARAMETERS"); old.isValid()) external->state.removeChild(old, nullptr);
                external->state.addChild(captureNativeParameters(*external), -1, nullptr);
            }
        }
        owner.closeWindowExplicitly();
    }
private:
    te::Plugin::WindowState& owner;
};
class BuiltinEditor final : public Component, private Timer {
public:
    explicit BuiltinEditor(te::Plugin& p) : plugin(p) {
        addAndMakeVisible(view);
        view.setViewedComponent(&rows, false);
        for (auto* ap : plugin.getAutomatableParameters()) {
            auto label = std::make_unique<Label>();
            label->setText(ap->getParameterName(), dontSendNotification);
            rows.addAndMakeVisible(*label);
            labels.push_back(std::move(label));
            auto slider = std::make_unique<Slider>(Slider::LinearHorizontal, Slider::TextBoxRight);
            slider->setRange(0, 1, 0);
            slider->setValue(ap->getCurrentNormalisedValue(), dontSendNotification);
            slider->setEnabled(controllingMacro(plugin, ap->paramID).isEmpty());
            slider->textFromValueFunction = [ap](double) { return ap->getCurrentValueAsString(); };
            slider->onDragStart = [this, ap] { plugin.edit.getUndoManager().beginNewTransaction("Plugin parameter"); ap->parameterChangeGestureBegin(); };
            auto* control = slider.get();
            slider->onValueChange = [ap, control] { ap->setNormalisedParameter((float)control->getValue(), sendNotification); };
            slider->onDragEnd = [this, ap] { ap->parameterChangeGestureEnd(); plugin.edit.getUndoManager().beginNewTransaction(); };
            rows.addAndMakeVisible(*slider);
            sliders.push_back(std::move(slider)); parameters.push_back(ap);
        }
        setSize(660, jlimit(160, 760, (int)sliders.size() * 36));
        startTimerHz(10);
    }
    void resized() override {
        view.setBounds(getLocalBounds());
        rows.setSize(jmax(100, getWidth() - 20), jmax(getHeight(), (int)sliders.size() * 36));
        for (size_t i = 0; i < sliders.size(); ++i) {
            labels[i]->setBounds(8, (int)i * 36, 210, 32);
            sliders[i]->setBounds(224, (int)i * 36, rows.getWidth() - 232, 32);
        }
    }
private:
    void timerCallback() override {
        for (size_t i = 0; i < sliders.size(); ++i) if (!sliders[i]->isMouseButtonDown()) {
            sliders[i]->setValue(parameters[i]->getCurrentNormalisedValue(), dontSendNotification);
            sliders[i]->setEnabled(controllingMacro(plugin, parameters[i]->paramID).isEmpty());
        }
    }
    te::Plugin& plugin;
    Component rows;
    Viewport view;
    std::vector<std::unique_ptr<Label>> labels;
    std::vector<std::unique_ptr<Slider>> sliders;
    std::vector<te::AutomatableParameter*> parameters;
};
class BuiltinWindow final : public DocumentWindow {
public:
    explicit BuiltinWindow(te::Plugin::WindowState& state)
        : DocumentWindow(state.plugin.getName(), Colour(0xff0e1014), closeButton), owner(state) {
        setUsingNativeTitleBar(true);
        setContentOwned(new BuiltinEditor(state.plugin), true);
        setResizable(true, false);
        centreWithSize(getWidth(), getHeight()); setVisible(true);
    }
    void closeButtonPressed() override { owner.closeWindowExplicitly(); }
private:
    te::Plugin::WindowState& owner;
};
class HostUI final : public te::UIBehaviour {
    std::unique_ptr<Component> createPluginWindow(te::PluginWindowState& state) override {
        if (auto* s = dynamic_cast<te::Plugin::WindowState*>(&state)) {
            if (auto* p = dynamic_cast<te::ExternalPlugin*>(&s->plugin))
                if (auto* instance = p->getAudioPluginInstance()) {
                    if (remotePlugin::isRemote(instance)) {
                        remotePlugin::openEditor(*instance, pluginEditorOwner());
                        return {};
                    }
                    return std::make_unique<EditorWindow>(*s, *instance);
                }
            return std::make_unique<BuiltinWindow>(*s);
        }
        return {};
    }
};

Session::Session(File folder, bool devices, bool initialiseProject, File settingsDirectory, File startupProject)
    : engine(std::make_unique<SettingsStorage>(settingsDirectory), std::make_unique<HostUI>(),
             std::make_unique<DeviceBehaviour>(devices)), root(folder) {
    // Configure the private runtime before any edit is created, including --render sessions.
    installModulatorEngineHooks();
    installPluginIsolation(engine, root.getChildFile(".runtime/plugin-isolation"));
    static_cast<DeviceBehaviour&>(engine.getEngineBehaviour()).onExternalPluginCreated = [this](te::ExternalPlugin& plugin) {
        // Creation may precede assigning Session::edit while loading a new edit.
        // Observe immediately, but defer history/dirty-state work until it is ours.
        if (observedPlugins.insert(&plugin).second) plugin.addSelectableListener(this);
    };
    midiMapping = std::make_unique<MidiMapping>(*this);
    midiControllers = std::make_unique<MidiControllers>(*this);
    static_cast<DeviceBehaviour&>(engine.getEngineBehaviour()).setMidiHandler([this](auto& input, const auto& message) {
        return midiMapping && midiMapping->hasInputWork() && midiMapping->input(input.getDeviceID(), message, input.isEnabled());
    });
    audioDevicesInitialised = devices;
    if (devices) {
        auto& manager = engine.getDeviceManager().deviceManager;
        auto* device = manager.getCurrentAudioDevice();
        if (!device || !device->isOpen() || device->getActiveOutputChannels().isZero()
            || manager.getCurrentAudioDeviceType() == "Hosted Device") {
            engine.getPropertyStorage().removeProperty(te::SettingID::audio_device_setup);
            manager.closeAudioDevice();
            // Prefer WASAPI shared when recovering an unavailable or obsolete saved setup.
            XmlElement defaults("DEVICESETUP");
#if JUCE_WINDOWS
            defaults.setAttribute("deviceType", "Windows Audio");
#endif
            for (auto* type : manager.getAvailableDeviceTypes()) {
                if (type->getTypeName() != defaults.getStringAttribute("deviceType")) continue;
                type->scanForDevices();
                defaults.setAttribute("audioOutputDeviceName", type->getDeviceNames(false)[type->getDefaultDeviceIndex(false)]);
                defaults.setAttribute("audioInputDeviceName", type->getDeviceNames(true)[type->getDefaultDeviceIndex(true)]);
            }
            manager.initialise(te::DeviceManager::defaultNumChannelsToOpen,
                te::DeviceManager::defaultNumChannelsToOpen, &defaults, true);
        }
        refreshAudioDevices();
        if (auto* opened = manager.getCurrentAudioDevice(); opened && opened->isOpen()) {
            auto actual = audioSetupXml(manager);
            // JUCE can retain the failed saved XML after its automatic default-device
            // fallback. Pin the successful setup there too, before later change events save it.
            manager.initialise(te::DeviceManager::defaultNumChannelsToOpen,
                te::DeviceManager::defaultNumChannelsToOpen, actual.get(), false);
            engine.getPropertyStorage().setXmlProperty(te::SettingID::audio_device_setup, *actual);
            engine.getPropertyStorage().flushSettingsToDisk();
        }
    }
    registerTrackMonitoring(engine);
    registerDrumRack(engine);
    registerBuiltinDynamics(engine);
    registerBuiltinSynth(engine);
    registerBuiltinMultisample(engine);
    registerBuiltinDrumSynth(engine);
    registerBuiltinEPiano(engine);
    registerBuiltinOrgan(engine);
    registerBuiltinPhysMod(engine);
    registerBuiltinGranular(engine);
    registerBuiltinAnalysis(engine);
    registerPitchTune(engine);
    registerCueMix(engine);
    registerVcaEnvelopes(engine);
    registerRackMidiZone(engine);
    registerArpeggiator(engine);
    registerChordPads(engine);
    if (!initialiseProject) return;
    if (devices) engine.getDeviceManager().rescanMidiDeviceList();
    root.getChildFile(".runtime").createDirectory();
    autosaveEnabled = (bool)engine.getPropertyStorage().getPropertiesFile().getBoolValue("AFM_AUTOSAVE_ENABLED", true);
    autosaveSeconds = jlimit(1.0, 3600.0, (double)engine.getPropertyStorage().getPropertiesFile().getDoubleValue("AFM_AUTOSAVE_SECONDS", 120));
    autosaveVersions = jlimit(1, 50, engine.getPropertyStorage().getPropertiesFile().getIntValue("AFM_AUTOSAVE_VERSIONS", 10));
    startTimer(100);
    auto cache = root.getChildFile(".runtime/plugins.xml");
    if (auto xml = XmlDocument::parse(cache)) {
        engine.getPluginManager().knownPluginList.recreateFromXml(*xml);
        writePluginCatalog(engine, cache);
    }
    const auto action = engine.getPropertyStorage().getPropertiesFile().getValue("AFM_STARTUP_ACTION", "hub");
    const auto recent = startupProject != File() ? startupProject : action == "last" ? projectHub::lastProject(root) : File();
    if (recent != File()) {
        try { openProject(recent); return; }
        catch (const std::exception&) { /* openProject keeps the failed entry and its error. */ }
    }
    initialiseScratch();
    if (startupProject == File() && action == "new") newProject();
}
Session::~Session() {
    remotePlugin::setRecording(false);
    static_cast<DeviceBehaviour&>(engine.getEngineBehaviour()).setMidiHandler({});
    // The private injection thread uses the same controller/filter objects as
    // physical callbacks. Join it before either object can be destroyed.
    if (midiMapping) midiMapping->detach(true);
    midiControllers.reset();
    midiMapping.reset();
    static_cast<DeviceBehaviour&>(engine.getEngineBehaviour()).onExternalPluginCreated = {};
    stopTimer();
    detachStateListeners();
    audioTestTone.reset();
    stopChainPlayback(false);
    stopTakePreview();
    stopSampleJobs();
    for (auto& j : jobs) {
        if (j->libraryScan && !j->collected) {
            j->libraryScan->cancelled.store(true);
            j->libraryScan->worker.wait();
        }
        if (j->separation) stopSeparation(*j);
        if (j->analysis) stopAnalysis(*j);
        if (j->mix) stopMixJob(*j);
        if (j->process.isRunning()) {
            j->process.kill();
            j->process.waitForProcessToFinish(1000);
        }
        if (j->stems && !j->process.isRunning()) cleanStemFiles(*j);
        if (j->trackRender && !j->process.isRunning()) cleanTrackRenderFiles(*j);
        if (j->slicePads && !j->process.isRunning()) cleanSlicePadFiles(*j);
        if (j->pitch && !j->process.isRunning()) cleanPitch(*j);
        if (j->stemModelDownload && !j->process.isRunning()) cleanStemModelDownload(*j);
        if (j->kind == "render" && !j->process.isRunning()) {
            j->snapshotFile.deleteFile();
            floatExportSource(j->outputFile).deleteFile();
            exportStage(j->outputFile).deleteFile();
            if (!j->collected && !(bool)JSON::parse(j->resultFile)["ok"]) j->outputFile.deleteFile();
        }
    }
    if (edit) {
        edit->getTransport().stop(false, false);
        edit->getTransport().removeListener(this);
        unregisterFollowEdit(*edit);
        detachCueMixEdit(*edit);
    }
    recovery.reset();
    commandTransactions.reset();
    builtinContinuity.reset();
    edit.reset();
    if (isScratch()) removeScratch(projectFolder);
}
void Session::removeScratch(const File& folder) {
    const auto scratchRoot = root.getChildFile(".runtime/s");
    if (folder.getParentDirectory() == scratchRoot) folder.deleteRecursively(false);
}

bool Session::projectDirty() const {
    if (!edit) return false;
    auto& undo = edit->getUndoManager();
    return workingDirty || edit->getTransport().isRecording()
        || undo.getTimeOfUndoTransaction() != savedUndoTime || (undo.canRedo() ? undo.getTimeOfRedoTransaction() : Time()) != savedRedoTime
        || undo.getNumberOfUnitsTakenUpByStoredCommands() != savedUndoUnits;
}

void Session::resetProjectDirty() {
    auto& undo = edit->getUndoManager();
    savedUndoTime = undo.getTimeOfUndoTransaction();
    savedRedoTime = undo.canRedo() ? undo.getTimeOfRedoTransaction() : Time();
    savedUndoUnits = undo.getNumberOfUnitsTakenUpByStoredCommands();
    workingDirty = false;
    edit->resetChangedStatus();
}

var Session::projectState() const {
    return object({{"path", isScratch() ? var() : var(projectManifest.getFullPathName())},
        {"scratch", isScratch()}, {"dirty", projectDirty()}});
}

void Session::resolveUnsaved(const var& p) {
    const auto choice = p.hasProperty("unsaved") ? stringField(p, "unsaved") : String();
    require(choice.isEmpty() || choice == "save" || choice == "discard", "unsaved must be save or discard");
    if (!edit) return;
    if (projectDirty() && choice.isEmpty())
        throw projectHub::UnsavedChanges(isScratch() ? String::fromUTF8("未命名") : projectFolder.getFileName());
    // Finalise before deciding whether to publish so recorded takes reach the edit or history.
    const bool recording = edit->getTransport().isRecording();
    stopTakePreview();
    finishRecording();
    if (recording) workingDirty = true;
    if (projectDirty() && choice == "save") save();
    if (recording && choice == "discard" && recovery && !recovery->pending) {
        recovery->wait();
        captureNativeParameterState();
        edit->flushState();
        recovery->write(edit->state.createCopy(), autosaveVersions);
        recovery->wait();
        require(recovery->error.isEmpty(), recovery->error);
    }
}

void Session::initialiseScratch() {
    const auto oldScratch = isScratch() ? projectFolder : File();
    const auto nextId = Uuid().toString();
    const auto nextFolder = root.getChildFile(".runtime/s").getChildFile(nextId.substring(0, 12));
    replaceEdit([&] { return te::createEmptyEdit(engine, nextFolder.getChildFile(".session-path")); });
    projectFolder = nextFolder;
    projectManifest = File();
    projectId = nextId;
    recovery.reset();
    for (auto* track : te::getAudioTracks(*edit)) edit->deleteTrack(track);
    edit->playInStopEnabled = true;
    edit->tempoSequence.getTempo(0)->setBpm(120.0);
    edit->getUndoManager().clearUndoHistory();
    resetProjectDirty();
    removeScratch(oldScratch);
}

void Session::openProject(File path, const var& p) {
    const ScopedValueSetter<bool> operation(requestActive, true);
    const auto manifest = projectHub::manifestAt(path);
    const auto source = manifest.getSiblingFile("session.tracktionedit");
    if (edit && projectDirty() && !p.hasProperty("unsaved")) resolveUnsaved(p);
    require(!recovery || !recovery->pending, "Choose a recovery version before changing projects");
    const auto oldScratch = isScratch() ? projectFolder : File();
    const bool sameProject = recovery && manifest.getParentDirectory() == projectFolder;
    std::unique_ptr<ProjectRecovery> nextRecovery;
    var data;
    try {
        data = projectHub::readManifest(manifest);
        sampleEditor::rebuildMissing(projectHub::readEdit(source), source.getParentDirectory(), engine);
        if (!sameProject) nextRecovery = std::make_unique<ProjectRecovery>(manifest.getParentDirectory());
        resolveUnsaved(p);
        replaceEdit([&] { return te::loadEditFromFile(engine, source); });
    } catch (const projectHub::UnsavedChanges&) { throw; }
    catch (const std::exception& e) {
        try { projectHub::recordOpen(root, manifest, String::fromUTF8(e.what())); }
        catch (const std::exception&) { /* Preserve the actual project open error. */ }
        throw;
    }
    projectManifest = manifest;
    edit->playInStopEnabled = true;
    edit->initialiseAllPlugins();
    restoreNativeParameterState();
    for (auto* track : te::getAudioTracks(*edit)) repairEffectsAheadOfMonitor(*track);
    projectFolder = manifest.getParentDirectory();
    projectId = data["id"].toString();
    for (auto* track : te::getAudioTracks(*edit)) for (auto* item : track->getClips()) {
        if (auto* wave = dynamic_cast<te::WaveAudioClip*>(item); wave && wave->state.hasProperty("AFM_PITCH_STATE")) {
            const auto cache = wave->state["AFM_PITCH_CACHE"].toString();
            if (wave->state["AFM_PITCH_VERSION"] != wave->state["AFM_PITCH_CACHE_VERSION"]
                || (cache.isNotEmpty() && !te::SourceFileReference::findFileFromString(*edit, cache).existsAsFile())) {
                try { executePitch("pitch.render", object({{"clipId", wave->itemID.toString()}})); }
                catch (const std::exception&) { /* pitch.get exposes source/cache readiness for recovery. */ }
            }
        }
    }
    // Deserialisation, processor restore and pending cache work establish the
    // project's initial state and can create unnamed native transactions.
    edit->getUndoManager().clearUndoHistory();
    if (nextRecovery) recovery = std::move(nextRecovery);
    resetProjectDirty();
    autosavedRevision = -1; autosavedChange = -1;
    nextAutosave = Time::getMillisecondCounterHiRes() + autosaveSeconds * 1000;
    try { projectHub::recordOpen(root, manifest); }
    catch (const std::exception& e) {
        if (onActivity) onActivity(object({{"method", "projects.list"}, {"ok", false}, {"error", String::fromUTF8(e.what())}}));
    }
    removeScratch(oldScratch);
}
void Session::replaceEdit(const std::function<std::unique_ptr<te::Edit>()>& create) {
    stopTakePreview();
    stopSampleJobs();
    samplePeakCache.clear();
    sampleRenderErrors.clear();
    const auto previousState = edit ? edit->state.createCopy() : ValueTree();
    const auto previousFile = edit && edit->editFileRetriever ? edit->editFileRetriever() : File();
    if (midiControllers) midiControllers->detach();
    if (midiMapping) midiMapping->detach();
    if (onEditWillChange) onEditWillChange();
    const ScopeGuard resume([&] { if (onEditDidChange) onEditDidChange(); });
    if (edit) {
        auto& transport = edit->getTransport();
        transport.stop(false, false);
        transport.freePlaybackContext();
        transport.removeListener(this);
        transport.removeChangeListener(this);
    }
    if (midiMapping) midiMapping->clearLatencyObservation();
    stopMixAudition();
    mixAssistant.reset();
    detachStateListeners();
    pendingNativeRestores.clear();
    rangeClipboard.reset();
    commandTransactions.reset();
    builtinContinuity.reset();
    if (edit) {
        unregisterFollowEdit(*edit);
        detachCueMixEdit(*edit);
    }
    edit.reset();
    // Old processors must finish deletion before the replacement constructors
    // can pump messages or re-enter a shared native plugin module.
    te::deleteQueuedPlugins();
    try {
        edit = create();
        require(edit != nullptr, "Cannot create session");
    } catch (...) {
        if (previousState.isValid()) {
            te::Edit::Options options{engine, previousState, te::ProjectItemID{}};
            options.editFileRetriever = [previousFile] { return previousFile; };
            edit = te::Edit::createEdit(std::move(options));
            commandTransactions = std::make_unique<te::Edit::UndoTransactionInhibitor>(*edit);
            prepareEdit();
            edit->playInStopEnabled = true;
            edit->initialiseAllPlugins();
            restoreNativeParameterState();
        }
        throw;
    }
    commandTransactions = std::make_unique<te::Edit::UndoTransactionInhibitor>(*edit);
    prepareEdit();
}
void Session::prepareEdit() {
    registerFollowEdit(*edit);
    cueListen.clear();
    attachCueMixEdit(*edit, cueListen);
    pendingDrumAudition.reset();
    sceneCapture.reset();
    returnSceneTracks();
    clearPunchPostRoll();
    prepareTrackOutputs(*edit);
    auto click = edit->state.getChildWithName(te::IDs::CLICKTRACK);
    if (!click.hasProperty(te::IDs::emphasiseBars)) click.setProperty(te::IDs::emphasiseBars, true, nullptr);
    auto& transport = edit->getTransport();
    remotePlugin::setRecording(transport.isRecording());
    auto* undo = &edit->getUndoManager();
    prepareMidiRecall();
    transport.loopPoint1.referTo(transport.state, te::IDs::loopPoint1, undo);
    transport.loopPoint2.referTo(transport.state, te::IDs::loopPoint2, undo);
    transport.looping.referTo(transport.state, te::IDs::looping, undo);
    transport.addListener(this);
    transport.addChangeListener(this);
    builtinContinuity = std::make_unique<BuiltinContinuity>(*edit);
    recordingNotice.clear();
    restoreLegacyTakes();
    for (auto p : te::getAllPlugins(*edit, true)) seedParameterState(*p);
    for (auto* t : te::getAudioTracks(*edit)) refreshTrackModulatorTargets(*t);
    enableMidiInputs();
    inputRestorePending = true;
    restoreInputAssignments();
    undo->clearUndoHistory();
    attachStateListeners();
    publishFollowActionPlan(*edit);
    if (midiControllers) midiControllers->refresh();
    else if (midiMapping) midiMapping->refresh();
}
void Session::prepareForShutdown(const var& p) {
    const ScopedValueSetter<bool> operation(requestActive, true);
    resolveUnsaved(p);
}
void Session::finishRecording(bool keepPlaying) {
    if (automationModes && !keepPlaying) automationModes->finishPass();
    if (edit && edit->getTransport().isRecording()) {
        edit->getUndoManager().beginNewTransaction("Record");
        if (keepPlaying) edit->getTransport().stopRecording(false);
        else stopRecordingPass();
        remotePlugin::setRecording(edit->getTransport().isRecording());
        settleClipOrder(*edit);
        edit->getUndoManager().beginNewTransaction();
    }
}
void Session::save() {
    const ScopedValueSetter<bool> operation(requestActive, true);
    if (aiPlayers && aiPlayers->finishGesture()) ++revision;
    require(edit != nullptr, "No project loaded");
    if (isScratch()) { saveAs({}, false); }
    require(!recovery || !recovery->pending, "Choose a recovery version before saving");
    if (recovery) recovery->wait();
    captureNativeParameterState(true);
    projectHub::recordMediaSizes(edit->state, projectFolder, edit.get());
    auto editFile = projectFolder.getChildFile("session.tracktionedit");
    TemporaryFile tempEdit(editFile);
    require(te::EditFileOperations(*edit).writeToFile(tempEdit.getFile(), false), "Could not write session");
    require(tempEdit.overwriteTargetFileWithTemporary(), "Could not replace session");
    auto manifest = projectManifest;
    TemporaryFile tempManifest(manifest);
    auto data = object({{"format", "ai-for-music-project"}, {"schemaVersion", 1}, {"id", projectId},
        {"editFile", "session.tracktionedit"}, {"applicationVersion", "0.1.0"}});
    require(tempManifest.getFile().replaceWithText(JSON::toString(data, false))
        && tempManifest.overwriteTargetFileWithTemporary(), "Could not write project manifest");
    projectHub::writeMetadata(manifest, *edit);
    projectHub::saveVersion(projectFolder, editFile, false, autosaveVersions);
    resetProjectDirty();
    if (recovery) recovery->saved();
    nextAutosave = Time::getMillisecondCounterHiRes() + autosaveSeconds * 1000;
}
ValueTree captureNativeParameters(te::ExternalPlugin& plugin) {
    ValueTree values("AFM_NATIVE_PARAMETERS");
    values.setProperty("pluginVersion", plugin.desc.version, nullptr);
    if (auto* instance = plugin.getAudioPluginInstance()) {
        const bool remote = remotePlugin::isRemote(instance);
        const auto cached = remote ? remotePlugin::cachedParameterValues(*instance) : std::vector<float>{};
        require(!remote || cached.size() == (size_t)instance->getParameters().size(), "Isolated recovery parameter snapshot is unavailable");
        int index = 0;
        for (auto* parameter : instance->getParameters()) {
            if (parameter->isAutomatable() && !parameter->isMetaParameter()) {
                auto* hosted = dynamic_cast<HostedAudioProcessorParameter*>(parameter);
                ValueTree value("PARAM");
                value.setProperty("nativeId", hosted ? hosted->getParameterID() : "index:" + String(index), nullptr);
                value.setProperty("normalized", remote ? cached[(size_t)index] : parameter->getValue(), nullptr);
                values.addChild(value, -1, nullptr);
            }
            ++index;
        }
    }
    return values;
}

void applyNativeParameters(te::ExternalPlugin& plugin, const ValueTree& values) {
    if (!values.isValid() || values["pluginVersion"].toString() != plugin.desc.version) return;
    auto* instance = plugin.getAudioPluginInstance();
    if (!instance) return;
    std::map<String, float> savedValues;
    for (const auto& value : values) savedValues.emplace(value["nativeId"].toString(), (float)value["normalized"]);
    int index = 0;
    for (auto* parameter : instance->getParameters()) {
        auto* hosted = dynamic_cast<HostedAudioProcessorParameter*>(parameter);
        auto id = hosted ? hosted->getParameterID() : "index:" + String(index);
        const auto saved = savedValues.find(id);
        if (saved != savedValues.end() && parameter->isAutomatable() && !parameter->isMetaParameter()) {
            const float value = saved->second;
            if (std::isfinite(value) && value >= 0 && value <= 1 && std::abs(value - parameter->getValue()) > 1e-7f)
                parameter->setValueNotifyingHost(value);
        }
        ++index;
    }
    // A native write queues listener delivery. Synchronise Tracktion's cached
    // values now so the first automation block cannot skip its starting value
    // while the processor still holds the restored stopped-transport value.
    plugin.refreshParameterValues();
}

void Session::captureNativeParameterState(bool requireFreshCheckpoint) {
    const ScopedValueSetter<bool> operation(requestActive, true);
    // Pins own immutable accepted state/parameter tuples. They remain on this
    // export thread until the next capture or edit teardown, covering later TE
    // flushState/writeToFile calls without holding any processing/control locks.
    recoveryExportPins.clear();
    for (auto* track : te::getAudioTracks(*edit)) for (auto* item : track->getClips())
        if (auto* audio = dynamic_cast<te::AudioClipBase*>(item); audio && audio->isUsingARA())
            audio->captureARAStateToValueTree();
    const auto plugins = te::getAllPlugins(*edit, true);
    for (auto plug : plugins) if (auto* ext = dynamic_cast<te::ExternalPlugin*>(plug)) {
        if (pendingNativeRestores.contains(ext->itemID.toString())) {
            if (ext->isInitialising() || ext->isInitialisingAsync() || !ext->getAudioPluginInstance()) continue;
            restoreNativeParameterState(ext);
            pendingNativeRestores.erase(ext->itemID.toString());
        }
        if (auto* instance = ext->getAudioPluginInstance()) {
            refreshPluginIsolationCache(*ext);
            if (remotePlugin::isRemote(instance)) {
                const auto status = remotePlugin::status(*instance);
                const auto checkpointError = status["checkpointError"].toString();
                require(!requireFreshCheckpoint || status["status"].toString() != "running" || checkpointError.isEmpty(),
                    "Could not checkpoint " + ext->getName() + ": " + checkpointError);
                recoveryExportPins.push_back(remotePlugin::pinRecoveryExport(*instance));
            }
            // Remote values come from the same pinned accepted tuple as its raw
            // getStateInformation export, including during recording/faults.
            auto values = captureNativeParameters(*ext);
            if (auto old = ext->state.getChildWithName("AFM_NATIVE_PARAMETERS"); old.isValid())
                ext->state.removeChild(old, nullptr);
            ext->state.addChild(values, -1, nullptr);
        }
    }
}
void Session::restoreNativeParameterState(te::Plugin* only) {
    for (auto plug : te::getAllPlugins(*edit, true))
        if (!only || plug == only) {
            if (auto* ext = dynamic_cast<te::ExternalPlugin*>(plug)) {
                applyNativeParameters(*ext, ext->state.getChildWithName("AFM_NATIVE_PARAMETERS"));
            }
            refreshMappedParameters(*plug);
        }
}
void Session::queueNativeParameterRestore(te::Plugin& plugin) {
    if (!dynamic_cast<te::ExternalPlugin*>(&plugin)) return;
    te::Plugin::Ptr keepAlive(&plugin);
    auto id = plugin.itemID.toString();
    edit->getUndoManager().perform(new CallbackAction([this, id, keepAlive] {
        pendingNativeRestores.insert(id);
        if (!keepAlive->isInitialising()) {
            auto* external = dynamic_cast<te::ExternalPlugin*>(keepAlive.get());
            if (external->getAudioPluginInstance() && !external->isInitialisingAsync()) {
                restoreNativeParameterState(keepAlive.get());
                pendingNativeRestores.erase(id);
            }
        }
    }, [this, id, keepAlive] { pendingNativeRestores.erase(id); }));
}
te::AudioTrack* Session::track(const String& id) const {
    for (auto* t : te::getAudioTracks(*edit)) if (t->itemID.toString() == id) return t;
    throw std::runtime_error("Track not found");
}
te::MidiClip* Session::midiClip(const String& id) const {
    for (auto* t : te::getAudioTracks(*edit)) for (auto* c : t->getClips())
        if (c->itemID.toString() == id) if (auto* mc = dynamic_cast<te::MidiClip*>(c)) return mc;
    throw std::runtime_error("MIDI clip not found");
}
te::Clip* Session::clip(const String& id) const {
    for (auto* t : te::getAudioTracks(*edit)) for (auto* c : t->getClips())
        if (c->itemID.toString() == id) return c;
    throw std::runtime_error("Clip not found");
}
te::Plugin* Session::plugin(const String& id) const {
    for (auto p : te::getAllPlugins(*edit, true))
        if (p->itemID.toString() == id) {
            require(!isParallelRackMember(*p) || parallelRackForPlugin(*p), "Unfreeze the track before accessing its parallel devices");
            return p;
        }
    if (auto* owner = araClipForPlugin(*edit, id)) return owner->getARAProxy()->getPlugin();
    throw std::runtime_error("Plugin instance not found");
}
bool Session::isReadOnly(const String& method) {
    if (method == "sample.get" || method == "sample.plugin_targets" || method == "sample.device_sources" || method == "sample.peaks" || method == "sample.measure"
        || method == "sample.zero_crossing" || method == "sample.preview" || method == "sample.preview_stop"
        || method == "sample.audition" || method == "sample.export") return true;
    if (method == "projects.list" || method == "projects.trash_list" || method == "templates.list"
        || method == "startup.get" || method == "project.versions" || method == "project.media_report"
        || method == "project.reveal") return true;
    if (method == "file.save_text" || method == "file.save_binary" || method == "file.save_score_batch" || method == "score.get" || method == "font.outlines") return true;
    if (method == "logical.presets") return true;
    if (method == "cue.get" || method == "track.view" || method == "drum.pad_candidates") return true;
    if (method == "eq.match_status") return true;
    if (method.startsWith("library.")) return true;
    if (method == "pattern.get") return true;
    if (method == "players.list") return true;
    if (method == "mix.analyze" || method == "mix.get_plan" || method == "mix.cancel") return true;
    if (method == "tempo.detect_curve" || method == "tempo.get_curve" || method == "tempo.settings" || method == "recording.settings") return true;
    if (method == "test.realtime.get") return true;
    if (method == "ara.get" || method == "ara.plugins") return true;
    if (method == "pitch.get" || method == "pitch.cancel") return true;
    if (method == "stems.status" || method == "stems.cancel" || method == "stems.estimate") return true;
    if (method == "stems.models_status" || method == "stems.model_download") return true;
    if (method.startsWith("analysis.") && !method.startsWith("analysis.apply_") && method != "analysis.song_apply") return true;
    if (method == "sampler.upload" || method == "sampler.slice_preview" || method == "sampler.get" || method == "drum.kit_list") return true;
    if (isMultisampleReadOnly(method)) return true;
    if (method == "plugin.telemetry" || method == "plugin.analysis_subscribe" || method == "plugin.analysis_reset"
        || method == "plugin.pitch_tune_get") return true;
    if (method == "edit.history" || method == "plugins.manager_list") return true;
    if (method == "routing.latency") return true;
    if (method == "monitor.get" || method == "mixer.snapshots" || method == "mixer.snapshot_diff") return true;
    if (method == "tomi.export") return true;
    if (method == "audio.silence_detect") return true;   // strip-silence preview (AudioClipEdits)
    return method == "midi_controller.list" || method == "midi_map.list" || method == "test.midi.capture" || method == "plugins.settings" || method == "session.sync" || method == "recovery.status" || method == "session.get" || method == "plugins.list" || method == "plugin.parameters" || method == "plugin.isolation.status"
        || method == "jobs.get" || method == "audio.devices" || method == "audio.peaks" || method == "audio.transients" || method == "audio.transient_preview"
        || method == "takes.get" || method == "midi_takes.get" || method == "automation.params" || method == "plugin.state"
        || method == "preset.list" || method == "tempo.convert" || method == "section.preview" || method == "warp.get"
        || method == "chain.preview" || method == "scene.get" || method == "harmony.get" || method == "harmony.preview"
        || method == "drum.rack_get" || method == "drum.pattern_get" || method == "drum.pattern_preview" || method == "clip.crossfade_preview"
        || method == "groove.get" || method == "groove.capture_preview" || method == "groove.midi_preview"
        || method == "midi.recall_preview" || method == "track_versions.get" || method == "macro.get"
        || method == "modulator.get" || method == "modulator.values" || method == "rack.preview_note"
        || method == "articulation.map_get" || method == "articulation.clip_get" || method == "note.preview"
        || method == "chordpads.get" || method == "chordpads.suggest" || method == "chordpads.activity" || method == "chordpads.trigger" || method == "chordpads.audition";
}

// Tracktion deliberately doesn't update a parameter's explicit value when its
// ValueTree changes (automation can also change that tree). Refresh within the
// undo/redo call, where it cannot add a new transaction and erase redo history.
class ParameterRefreshAction final : public UndoableAction {
public:
    ParameterRefreshAction(te::Edit& e, bool onUndo, std::function<void()> after, te::Plugin* p)
        : edit(e), undoPhase(onUndo), afterRefresh(std::move(after)), target(p) {}
    bool perform() override {
        if (!undoPhase) {
            if (performed) refresh();
            else if (afterRefresh) afterRefresh();
        }
        performed = true;
        return true;
    }
    bool undo() override { if (undoPhase) refresh(); return true; }
private:
    void refresh() {
        juce::Array<te::Plugin*> plugins;
        if (target) plugins.add(target.get());
        else for (auto p : te::getAllPlugins(edit, true)) plugins.add(p);
        for (auto p : plugins) {
            // Automation updates the attached fader values too. Restore the
            // explicit mix when undo removes a curve, without creating actions
            // inside undo/redo or reflecting live automation in the snapshot.
            if (auto* volume = dynamic_cast<te::VolumeAndPanPlugin*>(p)) {
                if ((!volume->volParam->hasAutomationPoints() || (bool)p->state["AFM_VCA_CONTROL"])
                    && p->state.hasProperty("AFM_STATIC_VOLUME"))
                    volume->volume.setValue((float)p->state["AFM_STATIC_VOLUME"], nullptr);
                if (!volume->panParam->hasAutomationPoints() && p->state.hasProperty("AFM_STATIC_PAN"))
                    volume->pan.setValue((float)p->state["AFM_STATIC_PAN"], nullptr);
            }
            if (auto* send = dynamic_cast<te::AuxSendPlugin*>(p); send && !send->gain->hasAutomationPoints()
                && p->state.hasProperty(staticSendProperty))
                send->gainLevel.setValue((float)p->state[staticSendProperty], nullptr);
            if (auto* cueSend = dynamic_cast<CueSendPlugin*>(p)) {
                if (!cueSend->gain->hasAutomationPoints() && p->state.hasProperty(staticCueGainProperty))
                    cueSend->gainValue.setValue((float)p->state[staticCueGainProperty], nullptr);
                if (!cueSend->pan->hasAutomationPoints() && p->state.hasProperty(staticCuePanProperty))
                    cueSend->panValue.setValue((float)p->state[staticCuePanProperty], nullptr);
            }
            if (p->state[te::IDs::type].toString() == vcaEnvelopeType && p->state.hasProperty("AFM_STATIC_VCA_LEVEL"))
                p->state.setProperty("level", p->state["AFM_STATIC_VCA_LEVEL"], nullptr);
            for (auto* ap : p->getAutomatableParameters()) ap->updateFromAttachedValue();
            refreshMacroValues(*p);
            if (auto* rack = parallelRack(*p))
                if (auto* selector = rackSelector(*rack)) selector->updateFromAttachedValue();
        }
        for (auto p : plugins) refreshMappedParameters(*p);
        if (!target) {
            for (auto* t : te::getAudioTracks(edit)) {
                for (auto* mod : trackModulators(*t))
                    for (auto* ap : mod->getAutomatableParameters()) ap->updateFromAttachedValue();
                refreshTrackModulatorTargets(*t);
            }
        }
        if (afterRefresh) afterRefresh();
    }
    te::Edit& edit;
    te::Plugin::Ptr target;
    bool undoPhase;
    bool performed = false;
    std::function<void()> afterRefresh;
};
void beginParameterEdit(te::Edit& edit, std::function<void()> afterRefresh, te::Plugin* target) {
    edit.getUndoManager().perform(new ParameterRefreshAction(edit, true, std::move(afterRefresh), target));
}
void endParameterEdit(te::Edit& edit, std::function<void()> afterRefresh, te::Plugin* target) {
    edit.getUndoManager().perform(new ParameterRefreshAction(edit, false, std::move(afterRefresh), target));
}
// Live updates retain a resolved parameter, so update cost is independent of the edit size.
Session::LiveGesture Session::resolveLiveTarget(const var& target) {
    const auto args = target["params"];
    LiveGesture gesture;
    gesture.method = stringField(target, "method");
    te::VolumeAndPanPlugin* volume = nullptr;
    if (gesture.method == "track.gain" || gesture.method == "track.pan" || gesture.method == "vca.gain") {
        const auto trackId = stringField(args, gesture.method == "vca.gain" ? "vcaId" : "trackId");
        auto* owner = trackId == "master" ? nullptr : track(trackId);
        require(gesture.method != "vca.gain" || (owner && isVcaTrack(*owner)), "Select a VCA controller");
        volume = owner ? owner->getVolumePlugin() : edit->getMasterVolumePlugin().get();
        gesture.field = gesture.method == "track.pan" ? "pan" : "db";
    } else if (gesture.method == "rack.branch_set") {
        auto* rack = parallelRack(*plugin(stringField(args, "rackId")));
        require(rack != nullptr, "Parallel rack unavailable");
        volume = findParallelBranch(*rack, stringField(args, "branchId")).mix;
        gesture.field = stringField(args, "parameter");
        require(gesture.field == "gainDb" || gesture.field == "pan", "Unknown branch parameter");
    } else if (gesture.method == "routing.send_set") {
        auto* destination = track(stringField(args, "returnId"));
        auto* input = destination->pluginList.findFirstPluginOfType<te::AuxReturnPlugin>();
        require(input != nullptr, "Return unavailable");
        auto* send = track(stringField(args, "trackId"))->getAuxSendPlugin(input->busNumber.get());
        require(send != nullptr, "Send not found");
        gesture.owner = send;
        gesture.parameter = send->gain;
        gesture.field = "db";
        gesture.staticProperty = staticSendProperty;
    } else if (gesture.method == "cue.send_set") {
        auto* send = findCueSendPlugin(*track(stringField(args, "trackId")), stringField(args, "cueId"));
        require(send != nullptr, "Cue send not found");
        const auto param = args.hasProperty("parameter") ? stringField(args, "parameter") : String("db");
        require(param == "db" || param == "pan", "Cue send parameter must be db or pan");
        gesture.owner = send;
        gesture.parameter = param == "pan" ? send->pan : send->gain;
        gesture.field = param == "pan" ? "pan" : "db";
        gesture.staticProperty = param == "pan" ? staticCuePanProperty : staticCueGainProperty;
    } else if (gesture.method == "macro.set") {
        auto* owner = track(stringField(args, "trackId"));
        require(!isFrozenTrack(*owner) && !isFreezing(*owner), String::fromUTF8("请先解冻轨道再编辑宏"));
        for (auto macro : trackMacros(*owner))
        if (macro->paramID == stringField(args, "macroId")) gesture.parameter = macro;
        gesture.track = owner;
        gesture.owner = owner->getVolumePlugin();
        gesture.field = "normalized";
    } else if (gesture.method == "plugin.parameter_set") {
        gesture.owner = plugin(stringField(args, "instanceId"));
        gesture.parameter = gesture.owner->getAutomatableParameterByID(stringField(args, "parameterId"));
        require(gesture.parameter != nullptr, "Parameter unavailable");
        require(controllingMacro(*gesture.owner, gesture.parameter->paramID).isEmpty(), String::fromUTF8("此参数由宏控制，请使用对应宏"));
        gesture.field = "normalized";
    } else require(false, "Unsupported live target");
    if (volume) {
        gesture.owner = volume;
        gesture.parameter = gesture.field == "pan" ? volume->panParam : volume->volParam;
        gesture.staticProperty = gesture.field == "pan" ? "AFM_STATIC_PAN" : "AFM_STATIC_VOLUME";
    }
    require(gesture.parameter != nullptr, "Parameter unavailable");
    return gesture;
}

var Session::executeLiveParameter(const var& p, const LiveGesture* resolved) {
    const auto ingressTicks = RealtimeLatencyProbe::enabled() ? Time::getHighResolutionTicks() : 0;
    const auto started = Time::getMillisecondCounterHiRes();
    const auto id = stringField(p, "gestureId");
    const auto phase = stringField(p, "phase");
    require(id.length() <= 128, "Gesture ID too long");
    if (phase == "begin") {
        require(!liveGestures.contains(id), "Gesture already active");
        require(liveGestures.size() < 32, "Too many live gestures");
        std::vector<LiveGesture> gestures;
        auto appendTarget = [&](const var& targetSpec) {
            if (targetSpec.isObject() && targetSpec["method"].toString() == "modulator.configure") {
                const auto& modParams = targetSpec["params"];
                require(modParams.isObject(), "modulator.configure live params must be an object");
                auto* modOwner = track(stringField(modParams, "trackId"));
                require(!isFrozenTrack(*modOwner) && !isFreezing(*modOwner), String::fromUTF8("请先解冻轨道再编辑调制器"));
                for (const auto& resolvedMod : resolveModulatorLiveTargets(*this, modParams)) {
                    LiveGesture g;
                    g.modulator = resolvedMod.modulator;
                    g.method = "modulator.configure";
                    g.settingName = resolvedMod.settingName;
                    g.minValue = resolvedMod.minVal;
                    g.maxValue = resolvedMod.maxVal;
                    if (resolvedMod.depthAssignment != nullptr) {
                        g.assignment = resolvedMod.depthAssignment;
                        g.parameter = resolvedMod.targetParam;
                        g.field = "modulator_depth";
                        g.before = resolvedMod.depthAssignment->value.get();
                        g.finalValue = resolvedMod.initialValue.value_or(g.before);
                    } else {
                        g.parameter = resolvedMod.settingParam;
                        g.field = "modulator_setting";
                        g.before = resolvedMod.settingParam->getCurrentExplicitValue();
                        g.finalValue = resolvedMod.initialValue.value_or(resolvedMod.settingParam->getCurrentValue());
                    }
                    gestures.push_back(std::move(g));
                }
            } else {
                gestures.push_back(resolveLiveTarget(targetSpec));
            }
        };
        if (p.hasProperty("targets")) {
            const auto* targets = p["targets"].getArray();
            require(targets && targets->size() > 0 && targets->size() <= 16, "Expected 1 to 16 live targets");
            for (const auto& target : *targets) appendTarget(target);
        } else if (resolved) {
            gestures.push_back(*resolved);
        } else {
            appendTarget(p["target"]);
        }
        require(!gestures.empty() && gestures.size() <= 16, "Expected 1 to 16 live targets");
        std::set<te::AutomatableParameter*> touched;
        std::set<te::AutomatableParameter::ModifierAssignment*> touchedAssignments;
        for (const auto& [key, active] : liveGestures) {
            for (const auto& gesture : active) {
                if (gesture.assignment) touchedAssignments.insert(gesture.assignment.get());
                else touched.insert(gesture.parameter.get());
            }
        }
        for (auto& gesture : gestures) {
            if (gesture.assignment) {
                require(touchedAssignments.insert(gesture.assignment.get()).second, "Modulator target already touched");
            } else {
                require(touched.insert(gesture.parameter.get()).second, "Parameter already touched");
                if (gesture.field != "modulator_setting") {
                    gesture.before = gesture.staticProperty.isNotEmpty()
                        ? (float)gesture.owner->state.getProperty(gesture.staticProperty, gesture.parameter->getCurrentExplicitValue())
                        : gesture.parameter->getCurrentExplicitValue();
                    gesture.finalValue = gesture.parameter->getCurrentValue();
                }
            }
        }
        try {
            for (auto& gesture : gestures) {
                if (gesture.assignment) {
                    applyModulatorDepthAssignment(*gesture.assignment, gesture.parameter.get(), gesture.finalValue);
                } else {
                    if (automationModes) automationModes->begin(*gesture.parameter);
                    gesture.parameter->setLiveParameter(gesture.finalValue, true);
                    if (gesture.modulator)
                        if (auto* tr = dynamic_cast<te::AudioTrack*>(gesture.parameter->getTrack()))
                            refreshTrackModulatorTargets(*tr);
                }
            }
        } catch (...) {
            for (auto& gesture : gestures) {
                if (gesture.assignment) {
                    applyModulatorDepthAssignment(*gesture.assignment, gesture.parameter.get(), gesture.before);
                } else {
                    if (automationModes) automationModes->end(*gesture.parameter, true);
                    gesture.parameter->setLiveParameter(gesture.before, false);
                    if (gesture.modulator)
                        if (auto* tr = dynamic_cast<te::AudioTrack*>(gesture.parameter->getTrack()))
                            refreshTrackModulatorTargets(*tr);
                }
            }
            throw;
        }
        liveGestures.emplace(id, std::move(gestures));
    } else {
        require(phase == "update" || phase == "end" || phase == "cancel", "Unknown gesture phase");
        auto it = liveGestures.find(id);
        require(it != liveGestures.end(), "Gesture not found");
        auto& gestures = it->second;
        if (phase != "cancel") {
            const auto* values = p["values"].getArray();
            const bool hasSettingsPatch = p.hasProperty("settings") && p["settings"].isObject();
            const bool hasDepthField = p.hasProperty("depth") || (p.hasProperty("target") && p["target"].isObject() && p["target"].hasProperty("depth"));
            require(values ? values->size() == (int)gestures.size()
                           : (hasSettingsPatch || hasDepthField || (gestures.size() == 1 && !p.hasProperty("values"))),
                "Live values must match targets");
            std::vector<float> next;
            std::vector<double> rawInputs;
            for (size_t index = 0; index < gestures.size(); ++index) {
                const auto& g = gestures[index];
                if (g.field == "modulator_depth") {
                    var valSource = p;
                    const char* key = "value";
                    if (values) valSource = object({{"value", (*values)[(int)index]}});
                    else if (!p.hasProperty("value") && p.hasProperty("depth")) key = "depth";
                    else if (!p.hasProperty("value") && p.hasProperty("target") && p["target"].isObject()) {
                        valSource = p["target"];
                        key = "depth";
                    }
                    const double raw = numberField(valSource, key, -1.0, 1.0);
                    rawInputs.push_back(raw);
                    next.push_back((float)raw);
                } else if (g.field == "modulator_setting") {
                    var valSource = p;
                    String key = "value";
                    if (values) valSource = object({{"value", (*values)[(int)index]}});
                    else if (hasSettingsPatch && p["settings"].hasProperty(Identifier(g.settingName))) {
                        valSource = p["settings"];
                        key = g.settingName;
                    }
                    const double raw = numberField(valSource, key.toRawUTF8(), g.minValue, g.maxValue);
                    rawInputs.push_back(raw);
                    next.push_back(g.parameter->snapToState(g.parameter->getValueRange().clipValue((float)raw)));
                } else {
                    const auto input = values ? object({{"value", (*values)[(int)index]}}) : p;
                    const double raw = numberField(input, "value", g.field == "normalized" ? 0 : g.field == "pan" ? -1 : -100,
                        g.field == "normalized" || g.field == "pan" ? 1 : (g.method == "track.gain" || g.method == "vca.gain" || g.method == "cue.send_set") ? 12 : 6);
                    rawInputs.push_back(raw);
                    const float value = (float)raw;
                    const auto physical = g.field == "normalized" ? g.parameter->valueRange.convertFrom0to1(value)
                        : g.field == "pan" ? value : te::decibelsToVolumeFaderPosition(value);
                    next.push_back(g.parameter->snapToState(g.parameter->getValueRange().clipValue(physical)));
                }
            }
            // Validate the entire update before any parameter can change.
            for (size_t index = 0; index < gestures.size(); ++index) {
                auto& g = gestures[index];
                const bool changedAtEnd = phase == "end" && g.finalValue != next[index];
                g.finalValue = next[index];
                if (g.assignment) {
                    applyModulatorDepthAssignment(*g.assignment, g.parameter.get(), g.finalValue);
                } else {
                    if ((phase == "update" || changedAtEnd) && !te::AutomatableParameter::nativeEdit)
                        RealtimeLatencyProbe::publish(*g.parameter, g.finalValue, rawInputs[index], ingressTicks, false);
                    g.parameter->setLiveParameter(g.finalValue, true);
                    if (g.modulator)
                        if (auto* tr = dynamic_cast<te::AudioTrack*>(g.parameter->getTrack()))
                            refreshTrackModulatorTargets(*tr);
                    if (automationModes && automationModes->owns(*g.parameter)) automationModes->update(*g.parameter, g.finalValue);
                }
            }
        }
        if (phase == "end" || phase == "cancel") {
            const auto completed = gestures;
            liveGestures.erase(it);
            std::vector<LiveGesture> staticChanges;
            for (const auto& gesture : completed) {
                if (!gesture.assignment && automationModes && automationModes->owns(*gesture.parameter))
                    automationModes->end(*gesture.parameter, phase == "cancel");
                else staticChanges.push_back(gesture);
                if (gesture.owner) markStateDirty(gesture.owner->state);
                else if (gesture.modulator) markStateDirty(gesture.modulator->state);
            }
            auto set = [staticChanges](bool before) {
                for (const auto& gesture : staticChanges) {
                    const auto value = before ? gesture.before : gesture.finalValue;
                    if (gesture.assignment) {
                        applyModulatorDepthAssignment(*gesture.assignment, gesture.parameter.get(), value);
                        if (gesture.modulator) gesture.modulator->changed();
                    } else if (gesture.modulator) {
                        gesture.parameter->setLiveParameter(value, false);
                        gesture.parameter->updateToFollowCurve(gesture.modulator->edit.getTransport().getPosition());
                        gesture.modulator->changed();
                        if (auto* tr = dynamic_cast<te::AudioTrack*>(gesture.parameter->getTrack()))
                            refreshTrackModulatorTargets(*tr);
                    } else {
                        gesture.parameter->setLiveParameter(value, false);
                        if (gesture.staticProperty.isNotEmpty())
                            gesture.owner->state.setProperty(gesture.staticProperty, value, nullptr);
                        gesture.parameter->updateToFollowCurve(gesture.owner->edit.getTransport().getPosition());
                        gesture.owner->changed();
                    }
                }
            };
            if (phase == "cancel") set(true);
            else if (!staticChanges.empty()) {
                edit->getUndoManager().beginNewTransaction(completed.front().method);
                edit->getUndoManager().perform(new CallbackAction(
                    [set] { set(false); }, [set] { set(true); }));
                edit->getUndoManager().beginNewTransaction();
            }
        }
    }
    return object({{"elapsedMicros", (Time::getMillisecondCounterHiRes() - started) * 1000.0},
        {"automationTimeSeconds", automationModes ? automationModes->clockPosition() : edit->getTransport().getPosition().inSeconds()}});
}

static bool editsMusicalState(const String& method) {
    if (method == "batch.apply" || method == "mixer.snapshot_recall") return true;
    if (sampleEditor::changesStack(method) || method == "sample.to_clip") return true;
    if ((method.startsWith("cue.") && method != "cue.get" && method != "cue.listen") || method == "transport.metronome_target") return true;
    if (method.startsWith("pattern.") && method != "pattern.get") return true;
    if (method == "mix.apply") return true;
    if (method.startsWith("players.") && method != "players.list") return true;
    if (method == "ara.enable" || method == "ara.disable") return true;
    if (method.startsWith("pitch.") && method != "pitch.get" && method != "pitch.cancel") return true;
    if (method.startsWith("analysis.apply_") || method == "analysis.song_apply") return true;
    if (method.startsWith("sampler.") || method.startsWith("drum.")) return true;
    if (method == "multisample.load") return true;
    if (method == "granular.load") return true;
    if (method == "project.key" || method.startsWith("arp.") || method == "chordpads.set") return true;
    return method.startsWith("track.") || method.startsWith("clip.") || (method.startsWith("midi.") && method != "midi.export")
        || method.startsWith("routing.") || method.startsWith("takes.")
        || method == "audio.import" || method == "audio.transient_apply" || (method.startsWith("plugin.") && method != "plugin.editor" && method != "plugin.isolation.reload")
        || method.startsWith("tempo.") || method.startsWith("timesig.") || method == "transport.loop" || method == "transport.metronome"
        || method == "transport.punch" || method == "transport.count_in" || method == "preset.apply" || method == "section.apply" || method.startsWith("warp.")
        || method.startsWith("midi_map.") || method.startsWith("track_versions.") || method == "macro.set" || method == "macro.recall_variation"
        || method == "modulator.configure" || method == "modulator.remove"
        || method.startsWith("rack.") || method == "automation.set" || method.startsWith("automation.point_curve")
        || (method.startsWith("range.") && method != "range.copy") || method.startsWith("folder.") || method.startsWith("vca.");
}

var Session::request(const var& envelope, Source source) {
    const auto taskMethod = envelope["method"].toString();
    const juce::MessageManager::ScopedTaskObservation task(
        source == Source::ui ? "request.ui" : "request.ai", taskMethod.toRawUTF8());
    const auto requestStarted = Time::getMillisecondCounterHiRes();
    const bool nestedRequest = requestActive;
    // Remote control waits pump JUCE messages. Keep this guard alive through the
    // catch/rollback path too, so a nested request cannot replace its processor.
    const ScopedValueSetter<bool> operation(requestActive, true);
    String id, method = envelope["method"].toString();
    const bool playerLive = method == "players.set" && envelope["params"].hasProperty("phase");
    const bool live = method == "parameter.live" || playerLive;
    if (midiMapping && !nestedRequest) midiMapping->drain();
    const bool liveCommit = live && envelope["params"]["phase"].toString() == "end";
    const bool keyQuery = method == "project.key" && !envelope["params"].hasProperty("root") && !envelope["params"].hasProperty("mode")
        && !envelope["params"].hasProperty("fold") && !envelope["params"].hasProperty("snap") && !envelope["params"].hasProperty("inherit")
        && !envelope["params"].hasProperty("referenceMode") && !envelope["params"].hasProperty("referenceTrackIds");
    const bool arpQuery = method == "arp.set" && envelope["params"].getDynamicObject()
        && envelope["params"].getDynamicObject()->getProperties().size() == 1;
    const bool logicalRead = method == "midi.logical" && isLogicalReadOnly(*this, envelope["params"]);
    // The synth's sound match runs in the background: reading or cancelling it does not edit the project.
    const bool synthMatchRead = (method == "plugin.synth_match" && envelope["params"]["action"].toString() != "start")
        || method == "plugin.synth_controls";  // on-screen wheels: performance input, not an edit
    const bool readCommand = isReadOnly(method) || keyQuery || arpQuery || logicalRead || synthMatchRead;
    bool transaction = false;
    auto report = [&](var response) {
        if (!readCommand && (!live || liveCommit)) syncHeaderDirty = true;
        if (!readCommand && (!live || liveCommit) && method.isNotEmpty() && onActivity) {
            auto event = object({{"source", source == Source::ui ? "ui" : "ai"}, {"method", method},
                {"ok", response["ok"]}, {"revision", response["revision"]}, {"at", Time::currentTimeMillis()}});
            if (!(bool)response["ok"]) event.getDynamicObject()->setProperty("error", response["error"]);
            onActivity(event);
        }
        return response;
    };
    try {
        id = stringField(envelope, "id");
        method = stringField(envelope, "method");
        require(envelope["params"].isObject(), "params must be an object");
        require(!nestedRequest, "Session is busy with another request; retry after it completes");
        auto fingerprint = JSON::toString(object({{"method", method}, {"params", envelope["params"]},
            {"source", source == Source::ui ? "ui" : "ai"}, {"expectedRevision", envelope["expectedRevision"]}}), true);
        for (const auto& cached : responses) if (cached.first == id) {
            require(cached.second.first == fingerprint, "Request ID reused with different content");
            return report(cached.second.second);
        }
        if (!live) for (auto& job : jobs) updateJob(*job);
        const bool readOnly = readCommand || (method == "jobs.cancel"
            && (libraryJob(envelope["params"]["jobId"].toString()) || isSampleJob(envelope["params"]["jobId"].toString())))
            || (method == "track.automation_mode"
            && !envelope["params"].hasProperty("mode") && !envelope["params"].hasProperty("glideMs"));
        if (!readOnly && method != "drum.pattern_save") drumSaveBurst = {};
        const bool startsTrackRender = method == "stems.separate" || method == "track.freeze" || method == "track.bounce"
            || (method == "audio.transient_apply" && envelope["params"]["mode"].toString() == "pads");
        const bool chainStop = method == "chain.stop" || (chainPlayback
            && (method == "transport.stop" || method == "transport.toggle"));
        const bool midiPreviewCommand = method == "midi_takes.audition" || method == "midi_takes.audition_stop";
        const bool midiPreviewStop = midiTakePreview && (method == "transport.stop" || method == "transport.toggle");
        const bool mixAuditionCommand = method == "mix.audition" || method == "mix.audition_stop";
        const bool sceneLive = method == "scene.launch" || method == "scene.stop" || method == "scene.return"
            || method == "scene.capture_begin" || method == "scene.capture_end" || method == "scene.capture_discard";
        const bool isAudition = method == "takes.audition" || method == "takes.audition_stop"
            || method == "harmony.audition" || method == "drum.pad_audition" || chainStop || sceneLive
            || midiPreviewCommand || midiPreviewStop || mixAuditionCommand;
        const bool chainSnapshot = method == "chain.play" || method == "chain.flatten";
        const bool libraryOnly = method == "preset.save" || method == "preset.update";
        const bool engineOnly = projectHub::handles(method) || method.startsWith("template.")
            || method == "plugins.set_state" || method == "plugins.rescan"
            || method == "startup.set" || method == "logical.preset_save" || method == "logical.preset_delete" || method == "cue.listen" || method == "tempo.settings_set" || method == "recording.settings_set" || method == "midi_controller.configure" || method == "midi_controller.apply_template" || method == "midi_map.focus" || method == "midi_map.learn" || method.startsWith("test.midi.") || method.startsWith("test.realtime.") || method == "plugins.settings_set" || method == "audio.set" || method == "audio.test_tone" || method == "audio.control_panel" || method == "autosave.set"
            || method.startsWith("monitor.") || method == "eq.match_learn";
        if ((method == "cue.listen" || logicalRead) && envelope.hasProperty("expectedRevision") && !envelope["expectedRevision"].isVoid()) {
            require(envelope["expectedRevision"].isInt() || envelope["expectedRevision"].isInt64(), "expectedRevision is required");
            require((int64)envelope["expectedRevision"] == revision, "Project changed; read state again");
        }
        if (!readOnly && !engineOnly) {
            require(!recovery || !recovery->pending || method == "recovery.choose", "Choose a recovery version before editing");
            if (source == Source::ai || envelope.hasProperty("expectedRevision")) {
                require(envelope["expectedRevision"].isInt() || envelope["expectedRevision"].isInt64(), "expectedRevision is required");
                require((int64)envelope["expectedRevision"] == revision, "Project changed; read state again");
            }
            if (sceneCapture && sceneCapture->active)
                require(method == "scene.launch" || method == "scene.stop" || method == "scene.return"
                    || method == "scene.follow_set" || method == "scene.follow_seed"
                    || method == "scene.capture_end" || method == "scene.capture_discard" || method == "transport.stop"
                    || method == "transport.toggle" || method == "project.save" || method == "plugin.editor" || method == "ara.editor",
                    "Finish scene capture before changing the project");
            if (method == "project.new" || method == "project.create" || method == "project.open" || method == "project.close"
                || method == "project.save_as" || method == "project.version_open" || method == "project.version_restore")
                require(!sceneCapture, "Write or discard the scene capture before changing projects");
            if (chainPlayback && !chainStop && method != "chain.play" && method != "project.save" && method != "midi.export")
                stopChainPlayback();
            if (midiTakePreview && !midiPreviewCommand && !midiPreviewStop && method != "midi.export") stopMidiTakePreview();
            if (!mixAuditionCommand && method != "project.save" && method != "midi.export") stopMixAudition();
            if (!live && aiPlayers && aiPlayers->finishGesture()) ++revision;
            // Drum saves validate before opening or joining their 300 ms undo group.
            transaction = !live && !method.startsWith("edit.") && !isAudition && !libraryOnly && method != "recovery.choose" && method != "midi.export" && method != "plugin.isolation.reload" && method != "drum.pattern_save";
            if (transaction) {
                const bool record = method == "transport.record" || (edit->getTransport().isRecording()
                    && (method == "transport.stop" || method == "transport.toggle"));
                const auto batchLabel = envelope["params"]["label"].toString().trim().substring(0, 100);
                const auto label = method == "batch.apply" && batchLabel.isNotEmpty() ? batchLabel : method;
                edit->getUndoManager().beginNewTransaction(record ? "Record" : label);
            }
        }
        te::Plugin::Ptr refreshTarget;
        const auto args = envelope["params"];
        if (method == "track.gain" || method == "track.pan" || method == "track.polarity") {
            const auto trackId = stringField(args, "trackId");
            refreshTarget = trackId == "master" ? edit->getMasterVolumePlugin().get() : track(trackId)->getVolumePlugin();
        } else if (method == "plugin.parameter_set") refreshTarget = plugin(stringField(args, "instanceId"));
        else if (method == "rack.branch_set") {
            if (auto* rack = parallelRack(*plugin(stringField(args, "rackId"))); rack && !args.hasProperty("muted") && !args.hasProperty("solo"))
                refreshTarget = findParallelBranch(*rack, stringField(args, "branchId")).mix;
        } else if (method == "routing.send_set") {
            auto* destination = track(stringField(args, "returnId"));
            if (auto* input = destination->pluginList.findFirstPluginOfType<te::AuxReturnPlugin>())
                refreshTarget = track(stringField(args, "trackId"))->getAuxSendPlugin(input->busNumber.get());
        } else if (method == "cue.send_set") {
            refreshTarget = findCueSendPlugin(*track(stringField(args, "trackId")), stringField(args, "cueId"));
        }
        auto result = execute(method, args);
        const bool queuedSampleRender = sampleEditor::changesStack(method) && result.hasProperty("jobId");
        if (method == "logical.preset_save" || method == "logical.preset_delete") {
            ++presetLibraryRevision;
            syncGlobalsDirty = true;
        }
        const bool drumSaved = method == "drum.pattern_save" && drumSaveBurst.id.isNotEmpty();
        if (aiPlayers && !live && !readOnly && (transaction || drumSaved) && !startsTrackRender && !queuedSampleRender
            && method != "project.save" && method != "project.save_as") aiPlayers->refresh(&edit->getUndoManager());
        if (method == "clip.duplicate" || method == "clip.split" || method == "track.duplicate"
            || (method.startsWith("range.") && method != "range.copy")) refreshAraClips(*edit);
        if (midiMapping && (method == "edit.undo" || method == "edit.redo" || method.startsWith("macro.")
            || method == "track.add" || method == "track.delete" || method == "plugin.load" || method == "batch.apply" || method == "plugin.remove"
            || method.startsWith("folder.") || method.startsWith("vca.") || method == "routing.send_set" || method.startsWith("cue."))) midiControllers->refresh();
        if (!live && !readOnly) {
            syncFolderControls(*edit);
            syncVcaMuteSolo(*edit);
            if (editsMusicalState(method) || method == "edit.undo" || method == "edit.redo") refreshVcaControls(*edit);
        }
        if (automationModes && !live && !readOnly
            && (editsMusicalState(method) || method == "edit.undo" || method == "edit.redo")) automationModes->refresh();
        if (!readOnly && !engineOnly && !queuedSampleRender) {
            // Tracktion clears its loading dirty flag on a delayed timer. Keep
            // command edits made immediately after open/recovery dirty as well.
            const bool scoreEdit = method.startsWith("score.");
            if (liveCommit || scoreEdit || (method == "recovery.choose" && args["version"].toString() == "autosave")) workingDirty = true;
            if (recovery && (liveCommit || scoreEdit || editsMusicalState(method) || method == "scene.follow_set" || method == "scene.follow_seed"
                || method == "edit.undo" || method == "edit.redo"
                || (method == "recovery.choose" && envelope["params"]["version"].toString() == "autosave")))
                recovery->edited = true;
            if (method == "render.start" || method == "render.cue" || method == "render.stems" || method == "jobs.cancel" || startsTrackRender || chainSnapshot) {
                // Serialising the render snapshot flushes temporary plugin state
                // into the edit tree. Drop those writes and keep the redo branch.
                edit->getUndoManager().undoCurrentTransactionOnly();
                edit->getUndoManager().beginNewTransaction();
            } else if ((transaction || drumSaved) && method != "scene.follow_set" && method != "scene.follow_seed") settleClipOrder(*edit);
            if (edit && !isAudition) publishFollowActionPlan(*edit);
            if (transaction && editsMusicalState(method) && edit->getUndoManager().getNumActionsInCurrentTransaction() > 0)
                endParameterEdit(*edit, {}, refreshTarget.get());
            if ((!live || liveCommit) && !startsTrackRender && !isAudition && !libraryOnly && !chainSnapshot && method != "midi.export" && method != "plugin.isolation.reload") ++revision;
            if ((method == "midi.logical" || method == "modulator.configure" || method == "chordpads.set") && result.isObject())
                result.getDynamicObject()->setProperty("revision", revision);
            // The next command closes this transaction. Deferred plugin setup
            // belongs to the command which inserted the plugin, not a new undo step.
            if (method == "project.new" || method == "project.create" || method == "project.open"
                || method == "project.close" || method == "project.version_open" || method == "project.version_restore") {
                edit->getUndoManager().clearUndoHistory();
                result = snapshot();
            }
        }
        if (method == "drum.pattern_save" && drumSaveBurst.id.isNotEmpty()) {
            drumSaveBurst.revision = revision;
            Array<const UndoableAction*> actions;
            edit->getUndoManager().getActionsInCurrentTransaction(actions);
            drumSaveBurst.tail = actions.getLast();
        }
        if (live && result.isObject())
            result.getDynamicObject()->setProperty("elapsedMicros",
                (Time::getMillisecondCounterHiRes() - requestStarted) * 1000.0);
        auto response = object({{"id", id}, {"ok", true}, {"revision", revision}, {"result", result}});
        if (method == "app.quit" && source == Source::ui && onQuitConfirmed) MessageManager::callAsync(onQuitConfirmed);
        responses.emplace_back(id, std::make_pair(fingerprint, response));
        if (responses.size() > 256) responses.pop_front();
        return report(response);
    } catch (const PluginBlocked&) {
        return report(object({{"id", id}, {"ok", false}, {"revision", revision},
            {"error", "Plugin is blocked"}, {"errorCode", "plugin_blocked"}}));
    } catch (const NoMidiInput&) {
        return report(object({{"id", id}, {"ok", false}, {"revision", revision},
            {"error", "no_midi_input"}, {"errorCode", "no_midi_input"}}));
    } catch (const projectHub::UnsavedChanges& e) {
        return report(object({{"id", id}, {"ok", false}, {"revision", revision}, {"error", "unsaved_changes"},
            {"errorCode", "unsaved_changes"}, {"projectName", e.projectName}}));
    } catch (const std::exception& e) {
        if (transaction && edit) {
            edit->getUndoManager().undoCurrentTransactionOnly();
            edit->getUndoManager().beginNewTransaction();
            publishFollowActionPlan(*edit);
        }
        auto failure = object({{"id", id}, {"ok", false}, {"revision", revision}, {"error", String::fromUTF8(e.what())}});
        if (dynamic_cast<const sampleEditor::RangeUnmappable*>(&e))
            failure.getDynamicObject()->setProperty("errorCode", "range_unmappable");
        return report(failure);
    }
}
}
