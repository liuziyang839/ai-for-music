#include "ExportAudio.h"
#include "ProjectHub.h"
#include "Commands.h"
#include "VcaControls.h"
#include "FollowActions.h"
#include "CrashDiagnostics.h"
#include "RemotePluginInstance.h"
#include "PluginIsolation.h"
#include "PluginManagement.h"
#include "PluginArchitecture.h"
#include "../tests/isolation/EngineGate.h"
#include "ControlServer.h"
#include "AudioDriverProbe.h"
#include "SlicePads.h"
#include "AutomationModes.h"
#include "MidiMapping.h"
#include "MidiControllers.h"
#include "WebHost.h"
#include "../tests/RecordingTestDevice.h"
#include "../tests/BuiltinHostBenchmark.h"
#include "BuiltinAnalysis.h"
#include "DrumRack.h"
#include "AnalysisWorker.h"
#include "MixAssistant.h"
#include "PitchEdits.h"
#include "SampleEditorPlugin.h"
#include "MessageThreadDiagnostics.h"
#include <future>
#include <cmath>

#if JUCE_WINDOWS
#include <windows.h>
#include <psapi.h>
extern "C" __declspec(dllimport) int __stdcall AllowSetForegroundWindow(unsigned long processId);
#endif

namespace afm {
using namespace juce;
namespace launch {
// The portable layout is "<folder>/Start Music.vbs" + "<folder>/app/AIForMusic.exe".
// Launching the exe directly (taskbar pin, shortcut, "Open with") must land in the
// same workspace and settings as the launcher script, or the user sees a second,
// empty copy of the program.
inline File portableFolder() {
    const auto appDir = File::getSpecialLocation(File::currentExecutableFile).getParentDirectory();
    const auto folder = appDir.getParentDirectory();
    return appDir.getFileName().equalsIgnoreCase("app") && folder.getChildFile("Start Music.vbs").existsAsFile() ? folder : File();
}
inline File projectArgument(const StringArray& args) {
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == "--workspace" || args[i] == "--dev-ui" || args[i] == "--settings-dir" || args[i] == "--crash-dump-dir") { ++i; continue; }
        if (args[i].startsWith("--") || !File::isAbsolutePath(args[i].unquoted())) continue;
        File f(args[i].unquoted());
        if (f.isDirectory()) f = f.getChildFile("project.aimusic");
        if (f.hasFileExtension("aimusic")) return f;
    }
    return {};
}
}
static int64 renderPeakMemory() {
#if JUCE_WINDOWS
    PROCESS_MEMORY_COUNTERS memory{sizeof(memory)};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory))) return (int64)memory.PeakWorkingSetSize;
#endif
    return 0;
}
class App final : public JUCEApplication, private Timer {
public:
    const String getApplicationName() override { return "AI for Music"; }
    const String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const String&) override {
        args = getCommandLineParameterArray();
        if (args.size() == 3 && args[0] == "--sample-plugin-worker") {
            resultFile = File(args[2]);
           #if JUCE_WINDOWS
            SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
            SetEnvironmentVariableW(L"AFM_DISABLE_HARDWARE_MIDI", L"1");
           #else
            setenv("AFM_DISABLE_HARDWARE_MIDI", "1", 1);
           #endif
            finish(sampleEditor::runOfflinePluginWorker(File(args[1])));
            return;
        }
        if (args.size() == 3 && args[0] == "--pitch-worker") {
            resultFile = File(args[2]);
            const File config(args[1]);
            analysisFuture = std::async(std::launch::async, [config] { return runPitchWorker(config); });
            startTimer(20); return;
        }
        if (args.size() == 3 && args[0] == "--analysis-worker") {
            resultFile = File(args[2]);
            const File config(args[1]), folder = File::getSpecialLocation(File::currentExecutableFile).getParentDirectory();
            analysisFuture = std::async(std::launch::async, [config, folder] { return analysis::runWorker(config, folder); });
            startTimer(20); return;
        }
        for (int i = 0; i < args.size(); ++i) if (args[i] == "--crash-dump-dir") {
            if (i + 1 >= args.size() || args[i + 1].startsWith("--")
                || !enableCrashDiagnostics(File::getCurrentWorkingDirectory().getChildFile(args[i + 1]).getFullPathName().toWideCharPointer())) {
                setApplicationReturnValue(1); quit(); return;
            }
            args.remove(i + 1); args.remove(i); --i;
        }
        if (args.size() == 3 && args[0] == "--plugin-host" && (args[1] == "--remote" || args[1] == "--remote-group")) {
            setApplicationReturnValue(remotePlugin::runChild(args)); quit(); return;
        }
        if (args.size() == 2 && args[0] == "--plugin-host") {
            setApplicationReturnValue(isolationGate::child(args[1])); quit(); return;
        }
        File settingsDirectory;
        for (int i = 0; i < args.size(); ++i) if (args[i] == "--settings-dir") {
            if (i + 1 >= args.size() || args[i + 1].startsWith("--")) {
                setApplicationReturnValue(1); quit(); return;
            }
            settingsDirectory = File::getCurrentWorkingDirectory().getChildFile(args[i + 1]);
            args.remove(i + 1); args.remove(i); --i;
        }
        if (args.size() == 3 && args[0] == "--scan") { scan(); quit(); return; }
        if (args.size() == 3 && args[0] == "--mix-worker") {
            resultFile = File(args[2]);
            finish(runMixWorkerProcess(File(args[1]), settingsDirectory));
            return;
        }
        if (args.size() == 3 && args[0] == "--probe-asio") {
            String error = "Invalid ASIO probe setup";
            if (auto setup = XmlDocument::parse(File(args[1])); setup && setup->getStringAttribute("deviceType") == "ASIO") {
                AudioDeviceManager manager;
                error = manager.initialise(2, 2, setup.get(), false);
                auto* device = manager.getCurrentAudioDevice();
                if (error.isEmpty() && (!device || !device->isOpen())) error = "ASIO output did not open";
                manager.closeAudioDevice();
            }
            File(args[2]).replaceWithText(JSON::toString(object({{"error", error}})));
            quit(); return;
        }
        if ((args.size() == 6 || args.size() == 7 || args.size() == 11 || args.size() == 12) && args[0] == "--render") {
            resultFile = File(args[4]);
            try {
                // Offline child processes never read or write the user's engine preferences.
                worker = std::make_unique<Session>(File(args[1]).getParentDirectory(), false, false,
                    settingsDirectory == File() ? resultFile.getSiblingFile(resultFile.getFileNameWithoutExtension() + ".settings") : settingsDirectory);
                readWorkerPluginCatalog(worker->engine, File(args[5]), !rendersSlicePads());
                worker->edit = te::loadEditFromFile(worker->engine, File(args[1]), te::Edit::EditRole::forRendering);
                require(worker->edit != nullptr, "Could not load render snapshot");
                prepareTrackOutputs(*worker->edit);
                refreshVcaControls(*worker->edit);
                if (args.size() >= 11 && args[7] == "cue") prepareCueRender(*worker->edit, args[8]);
                else if (args.size() >= 11 && args[8] != "master" && !rendersSlicePads()) isolateStem(args[7], args[8]);
                worker->edit->initialiseAllPlugins();
                started = Time::getMillisecondCounterHiRes(); startTimer(100);
            } catch (const std::exception& ex) { finish(object({{"ok", false}, {"error", ex.what()}})); }
            return;
        }
        File workspace = File::getSpecialLocation(File::userDocumentsDirectory).getChildFile("AI for Music");
        bool explicitWorkspace = false;
        for (int i = 0; i + 1 < args.size(); ++i) if (args[i] == "--workspace") { workspace = File(args[i + 1]); explicitWorkspace = true; }
        if (!explicitWorkspace) if (auto portable = launch::portableFolder(); portable != File()) {
            workspace = portable;
            // Same rule as Start Music.vbs: a sibling Settings folder wins.
            const auto settings = portable.getSiblingFile("Settings");
            if (settingsDirectory == File() && settings.isDirectory() && !args.contains("--test-inputs")
                && SystemStats::getEnvironmentVariable("AFM_SETTINGS_DIR", {}).trim().isEmpty())
                settingsDirectory = settings;
        }
        const auto launchRequest = workspace.getChildFile(".runtime/launch-request.json");
        const auto projectToOpen = launch::projectArgument(args);
        lock = std::make_unique<InterProcessLock>("AIForMusic-" + String::toHexString(workspace.getFullPathName().hashCode64()));
        if (!lock->enter(0)) {
            // Already open: hand the request to the running window instead of
            // exiting silently (FL/Ableton/Cubase all bring the open copy forward).
            if (!args.contains("--headless")) {
                launchRequest.getParentDirectory().createDirectory();
                launchRequest.replaceWithText(JSON::toString(object({{"open", projectToOpen == File() ? String() : projectToOpen.getFullPathName()}})));
               #if JUCE_WINDOWS
                AllowSetForegroundWindow(0xffffffffu);
               #endif
            }
            setApplicationReturnValue(2); quit(); return;
        }
        launchRequest.deleteFile();
        try {
            threadDiagnostics = MessageThreadDiagnostics::create(workspace);
            const bool testInputs = args.contains("--test-inputs");
            if (args.contains("--builtin-wrapper-benchmark") || args.contains("--builtin-analysis-benchmark") || args.contains("--builtin-sampler-benchmark"))
                require(args.contains("--headless") && !testInputs && !args.contains("--audio-devices"),
                    "Built-in benchmark requires --headless without audio devices or test inputs");
            require(!args.contains("--test-midi") || (testInputs && args.contains("--headless")),
                "--test-midi requires --headless --test-inputs");
            require(!args.contains("--test-latency") || (testInputs && args.contains("--headless")),
                "--test-latency requires --headless --test-inputs");
            if (testInputs && settingsDirectory == File()
                && SystemStats::getEnvironmentVariable("AFM_SETTINGS_DIR", {}).trim().isEmpty())
                settingsDirectory = workspace.getChildFile(".runtime/test-settings");
            session = std::make_unique<Session>(workspace,
                (!args.contains("--headless") || args.contains("--audio-devices")) && !testInputs, true, settingsDirectory, projectToOpen);
            session->onQuitConfirmed = [this] { quitDeferred = false; stopTimer(); quit(); };
            if (args.contains("--builtin-wrapper-benchmark")) {
                workspace.getChildFile(".runtime/builtin-wrapper.json").replaceWithText(JSON::toString(benchmarkBuiltinWrappers(*session)));
                quit(); return;
            }
            if (args.contains("--builtin-analysis-benchmark")) {
                workspace.getChildFile(".runtime/builtin-analysis-wrapper.json").replaceWithText(JSON::toString(benchmarkBuiltinAnalysisWrappers(*session)));
                quit(); return;
            }
            if (args.contains("--builtin-sampler-benchmark")) {
                workspace.getChildFile(".runtime/builtin-sampler-wrapper.json").replaceWithText(JSON::toString(benchmarkSamplerWrappers(*session)));
                quit(); return;
            }
            if (args.contains("--test-midi")) { session->midiMapping->enableTest(); session->midiControllers->refresh(); }
            if (args.contains("--test-latency")) session->midiMapping->enableLatencyTest();
            if (args.contains("--isolation-gate")) {
                require(testInputs && args.contains("--headless"), "Gate requires --headless --test-inputs");
                auto index = args.indexOf("--isolation-gate");
                require(index + 1 < args.size(), "Missing gate config");
                gate = std::make_unique<EngineGate>(*session, File(args[index + 1]));
                return;
            }
            if (testInputs) testDevices = std::make_unique<RecordingTestDevice>(*session);
            server = std::make_unique<ControlServer>(*session);
            if (!args.contains("--headless")) {
                String devUrl;
                for (int i = 0; i + 1 < args.size(); ++i) if (args[i] == "--dev-ui") devUrl = args[i + 1];
                web = std::make_unique<WebHost>(*session, devUrl);
                window = std::make_unique<Window>(*web, workspace.getChildFile(".runtime/window.txt")); window->setVisible(true);
                if (auto* peer = window->getPeer()) setPluginEditorOwner(reinterpret_cast<uintptr_t>(peer->getNativeHandle()));
                web->focusBrowser();
                launchWatch.start(launchRequest, [this](const var& request) {
                    if (window) { window->setMinimised(false); window->toFront(true); }
                    const auto path = request["open"].toString();
                    if (path.isNotEmpty()) openFromLaunch(File(path));
                });
            }
        } catch (const std::exception& ex) {
            workspace.getChildFile("startup-error.log").replaceWithText(ex.what()); setApplicationReturnValue(1); quit();
        }
    }
    void shutdown() override {
        stopTimer();
        if (session && session->edit) for (auto* p : te::getAllPlugins(*session->edit, true))
            if (auto* external = dynamic_cast<te::ExternalPlugin*>(p))
                if (auto* instance = external->getAudioPluginInstance(); remotePlugin::isRemote(instance)) remotePlugin::closeEditor(*instance);
        setPluginEditorOwner(0);
        launchWatch.stopTimer();
        window.reset(); web.reset(); server.reset(); testDevices.reset(); gate.reset(); session.reset(); worker.reset();
        threadDiagnostics.reset();
        if (lock) { lock->exit(); lock.reset(); }
    }
    void systemRequestedQuit() override {
        if (session && session->isRequestActive()) {
            quitDeferred = true;
            if (!isTimerRunning()) startTimer(50);
            return;
        }
        try { if (session) session->prepareForShutdown(); }
        catch (const projectHub::UnsavedChanges& e) {
            if (session->onQuitRequested)
                session->onQuitRequested(object({{"errorCode", "unsaved_changes"}, {"projectName", e.projectName}}));
            return;
        }
        catch (const std::exception& ex) { AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon, String::fromUTF8("保存失败"), ex.what()); return; }
        quitDeferred = false; stopTimer(); quit();
    }
private:
    struct Window final : DocumentWindow {
        Window(Component& content, File stateFile) : DocumentWindow("AI for Music", Colour(0xff1b1d20), allButtons), stateFile(stateFile) {
            setUsingNativeTitleBar(true); setContentNonOwned(&content, false); setResizable(true, false);
            // Fit the user area of the screen we open on (HiDPI laptops can have < 1000 logical px of height).
            auto area = Desktop::getInstance().getDisplays().getPrimaryDisplay()->userBounds.toNearestInt();
            setResizeLimits(jmin(960, area.getWidth()), jmin(600, area.getHeight()), 16384, 16384);
            auto saved = stateFile.loadFileAsString();
            if (saved.isEmpty() || !restoreWindowStateFromString(saved)) {
                setBounds(area.withSizeKeepingCentre(jmin(1600, area.getWidth() - 40), jmin(1000, area.getHeight() - 40)));
                setFullScreen(true); // maximised, keeps the native title bar and its buttons
            }
            // Never leave the title bar off-screen (e.g. after a monitor change).
            auto b = getBounds();
            auto onScreen = Desktop::getInstance().getDisplays().getDisplayForRect(b);
            if (onScreen == nullptr || !onScreen->userBounds.toNearestInt().intersects(b) || b.getY() < onScreen->userBounds.getY())
                setBounds(area.withSizeKeepingCentre(jmin(b.getWidth(), area.getWidth()), jmin(b.getHeight(), area.getHeight())));
        }
        ~Window() override { stateFile.replaceWithText(getWindowStateAsString()); }
        void activeWindowStatusChanged() override {
            DocumentWindow::activeWindowStatusChanged();
            if (isActiveWindow()) if (auto* host = dynamic_cast<WebHost*>(getContentComponent())) host->focusBrowser();
        }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
        File stateFile;
    };
    struct LaunchWatch final : Timer {
        File file; std::function<void(const var&)> handle;
        void start(File f, std::function<void(const var&)> h) { file = std::move(f); handle = std::move(h); startTimer(300); }
        void timerCallback() override {
            if (!file.existsAsFile()) return;
            const auto request = JSON::parse(file.loadFileAsString());
            file.deleteFile();
            if (handle) handle(request);
        }
    } launchWatch;
    void openFromLaunch(File project) {
        if (!session || !project.existsAsFile() || session->projectFolder == project.getParentDirectory()) return;
        if (session->isRequestActive()) { Timer::callAfterDelay(200, [this, project] { openFromLaunch(project); }); return; }
        const auto result = session->request(object({{"id", "launch-open"}, {"method", "project.open"},
            {"params", object({{"path", project.getFullPathName()}})}}), Session::Source::ui);
        if (!(bool)result["ok"])
            AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon, String::fromUTF8("无法打开工程"),
                project.getFullPathName() + "\n" + result["error"].toString());
    }
    StringArray args;
    std::unique_ptr<InterProcessLock> lock;
    std::unique_ptr<MessageThreadDiagnostics> threadDiagnostics;
    std::unique_ptr<Session> session;
    std::unique_ptr<EngineGate> gate;
    std::unique_ptr<RecordingTestDevice> testDevices;
    std::unique_ptr<ControlServer> server;
    std::unique_ptr<WebHost> web;
    std::unique_ptr<Window> window;
    std::unique_ptr<Session> worker;
    std::future<var> analysisFuture;
    File resultFile;
    double started = 0;
    bool quitDeferred = false;
    bool rendersSlicePads() const { return args.size() == 11 && args[7] == "clip_pads"; }
    void finish(var result) {
        resultFile.replaceWithText(JSON::toString(result, false));
        setApplicationReturnValue((bool)result["ok"] ? 0 : 1); stopTimer(); quit();
    }
    void scan() {
        resultFile = File(args[2]);
        try {
            std::unique_ptr<AudioPluginFormat> format;
            if (File(args[1]).hasFileExtension("dll"))
                require(pluginBinaryBits(File(args[1])) == 64, pluginBinaryBits(File(args[1])) == 32
                    ? String::fromUTF8("32 位插件不受支持") : String("Unsupported or invalid PE plugin binary"));
            if (File(args[1]).hasFileExtension("dll")) format = std::make_unique<VSTPluginFormat>();
            else format = std::make_unique<VST3PluginFormat>();
            OwnedArray<PluginDescription> types;
            format->findAllTypesForFile(types, args[1]);
            Array<var> xml;
            for (auto* d : types) {
                // JUCE's legacy scanner keeps the DLL basename in name and puts
                // effGetEffectName in descriptiveName. Prefer the plugin's own
                // name without replacing shell subplugin identities.
                if (d->pluginFormatName == "VST" && !d->hasSharedContainer && d->descriptiveName.isNotEmpty())
                    d->name = d->descriptiveName;
                if (auto entry = d->createXml()) xml.add(entry->toString());
            }
            require(!xml.isEmpty(), "No loadable VST2/VST3 plugin found");
            finish(object({{"ok", true}, {"plugins", xml}}));
        } catch (const std::exception& ex) { finish(object({{"ok", false}, {"error", ex.what()}})); }
    }
    void isolateStem(const String& mode, const String& trackId) {
        auto& edit = *worker->edit;
        auto* target = worker->track(trackId);
        const auto tracks = te::getAudioTracks(edit);
        const bool trackPrint = mode.startsWith("track_");
        if (mode == "tracks" || trackPrint) {
            target->getOutput().setOutputToDefaultDevice(false);
            for (auto* track : tracks) {
                if (!trackPrint || track == target) track->setMute(false);
                track->setSolo(false);
            }
        }
        if (trackPrint) {
            if (mode == "track_source") {
                const auto prefix = pluginsToFreeze(*target, true);
                for (auto* plugin : userPlugins(target->pluginList))
                    if (!prefix.contains(plugin)) plugin->deleteFromParent();
            }
            const auto plugins = target->pluginList.getPlugins();
            for (auto* plugin : plugins)
                if (dynamic_cast<te::AuxSendPlugin*>(plugin) || dynamic_cast<te::VolumeAndPanPlugin*>(plugin)
                    || plugin->state[te::IDs::type].toString() == vcaGainType)
                    plugin->deleteFromParent();
        }
        // Silencing an output with a fader preserves all its upstream processing
        // and aux sends. Muting the track would also cut the signal feeding a return.
        edit.ensureNumberOfAudioTracks(tracks.size() + 1);
        const auto all = te::getAudioTracks(edit);
        require(all.size() == tracks.size() + 1, "Could not create the render sink");
        auto* sink = all.getLast();
        sink->getVolumePlugin()->setSliderPos(0.0f);
        for (auto* track : tracks)
            if (track != target && track->getOutput().getDestinationTrack() == nullptr)
                track->getOutput().setOutputToTrack(sink);
        edit.dispatchPendingUpdatesSynchronously();
    }
    static void trimPreroll(WavAudioFormat& wav, const File& source, const File& output, double start) {
        std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(source.createInputStream().release(), true));
        require(reader != nullptr, "Could not read the rendered track");
        const auto first = (int64)std::llround(start * reader->sampleRate);
        require(reader->lengthInSamples > first, "The rendered track has no samples after preroll");
        std::unique_ptr<OutputStream> stream = output.createOutputStream();
        require(stream != nullptr, "Could not open the trimmed audio");
        auto options = AudioFormatWriterOptions{}.withSampleRate(reader->sampleRate).withNumChannels(2)
            .withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint);
        auto writer = wav.createWriterFor(stream, options);
        require(writer && writer->writeFromAudioReader(*reader, first, reader->lengthInSamples - first),
            "Could not trim rendered audio to the selected range");
    }
    void timerCallback() override {
        if (analysisFuture.valid()) {
            if (analysisFuture.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) finish(analysisFuture.get());
            return;
        }
        if (quitDeferred) {
            if (session && session->isRequestActive()) return;
            quitDeferred = false; stopTimer(); systemRequestedQuit(); return;
        }
        try {
            for (auto p : te::getAllPlugins(*worker->edit, true)) {
                if (p->isInitialising() || (dynamic_cast<te::ExternalPlugin*>(p) && dynamic_cast<te::ExternalPlugin*>(p)->isInitialisingAsync())) {
                    require(Time::getMillisecondCounterHiRes() - started < 120000, "Plugin initialization timed out"); return;
                }
            }
            // Source proxies must finish while the message loop can dispatch their jobs.
            // RenderTask runs synchronously below and cannot service proxy timers itself.
            bool pendingAudio = false;
            for (auto* track : te::getAudioTracks(*worker->edit)) for (auto* item : track->getClips())
                if (auto* audio = dynamic_cast<te::AudioClipBase*>(item); audio && audio->getIsReversed()) {
                    const auto before = audio->getAudioFile();
                    if (!before.getFile().existsAsFile()) worker->engine.getAudioFileManager().validateFile(before, true);
                    audio->updateSourceFile();
                    const auto ready = audio->getAudioFile();
                    pendingAudio |= !ready.getFile().existsAsFile() || !ready.isValid();
                }
            pendingAudio |= worker->engine.getRenderManager().getNumJobs() > 0;
            if (pendingAudio) {
                require(Time::getMillisecondCounterHiRes() - started < 120000, "Audio proxy generation timed out");
                return;
            }
            stopTimer();
            // A plugin that isn't installed/licensed on this machine must not block the export:
            // bypass it in this throwaway render snapshot (as live playback does) and report it.
            StringArray missingPlugins;
            Array<var> missingPluginErrors;
            for (auto p : te::getAllPlugins(*worker->edit, true))
                if (auto* ext = dynamic_cast<te::ExternalPlugin*>(p); ext && ext->getAudioPluginInstance() == nullptr) {
                    missingPlugins.addIfNotAlreadyThere(ext->getName());
                    if (missingPluginErrors.size() < 32)
                        missingPluginErrors.add(object({{"name", ext->getName()}, {"instanceId", ext->itemID.toString()},
                            {"error", ext->getLoadError()}}));
                    ext->setEnabled(false);
                }
            worker->restoreNativeParameterState();
            for (auto* track : te::getAudioTracks(*worker->edit))
                for (const auto& target : automationTargets(*track))
                    target.parameter->setAutomationReadEnabled(automationMode(*track) != "off");
            registerFollowEdit(*worker->edit);
            publishFollowActionPlan(*worker->edit);
            WavAudioFormat wav;
            FlacAudioFormat flac;
            te::Renderer::Parameters params(*worker->edit);
            const File destination(args[2]);
            AudioExportFormat format{destination.getFileExtension().substring(1).toLowerCase(),
                args.size() >= 11 ? args[9].getIntValue() : 48000, args.size() >= 11 ? args[10].getIntValue() : 24};
            if (args.size() == 12) {
                const auto options = JSON::parse(args[11]);
                require(options.isObject(), "Invalid export worker options");
                format.quality = options["quality"];
                format.bitrateKbps = options["bitrateKbps"];
                format.dither = options["dither"].toString();
                format.loudness = options["loudness"];
            }
            const bool transcode = args.size() == 12 && format.needsFloatSource();
            const bool isFlac = format.name == "flac";
            var exportMetadata = object({});
            const double startSeconds = args.size() >= 7 ? args[6].getDoubleValue() : 0.0;
            const bool needsPreroll = args.size() == 11 && args[7].startsWith("track_") && startSeconds > 0.0;
            params.destFile = needsPreroll ? destination.getSiblingFile(destination.getFileNameWithoutExtension() + ".preroll.wav") : destination;
            if (transcode) params.destFile = floatExportSource(destination);
            params.audioFormat = isFlac && !transcode ? static_cast<AudioFormat*>(&flac) : static_cast<AudioFormat*>(&wav);
            params.bitDepth = transcode ? 32 : format.bitDepth;
            params.sampleRateForAudio = format.sampleRate;
            params.blockSizeForAudio = shouldRenderSceneSlots(*worker->edit) ? 256 : offlineRenderBlockSize;
            params.tracksToDo = te::toBitSet(te::getAllTracks(*worker->edit));
            params.time = {te::TimePosition::fromSeconds(needsPreroll ? 0.0 : startSeconds),
                te::TimePosition::fromSeconds(startSeconds + args[3].getDoubleValue())};
            const bool stemInput = args.size() == 11 && args[7] == "clip_separation";
            params.usePlugins = !rendersSlicePads() && !stemInput;
            params.useMasterPlugins = !stemInput && (args.size() < 11 || args[8] == "master");
            params.canRenderInMono = rendersSlicePads();
            if (args.size() >= 11) params.channelConfig = te::ChannelConfiguration::stereo();
            const te::Edit::ScopedRenderStatus renderStatus(*worker->edit, false);
            te::Renderer::RenderTask task("Export", params, nullptr, nullptr);
            while (task.runJob() == ThreadPoolJob::jobNeedsRunningAgain) {}
            require(task.errorMessage.isEmpty() && params.destFile.existsAsFile(), "Render failed: " + task.errorMessage);
            if (needsPreroll) trimPreroll(wav, params.destFile, destination, startSeconds);
            AudioFormatManager formats; formats.registerBasicFormats();
            if (transcode) {
                std::unique_ptr<AudioFormatReader> source(formats.createReaderFor(params.destFile));
                require(source && source->lengthInSamples > 0 && source->numChannels == 2, "Could not read float export source");
                encodeExport(*source, destination, format, *exportMetadata.getDynamicObject());
                source.reset();
                require(params.destFile.deleteFile(), "Could not remove float export source");
            }
            std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(destination));
            require(reader && reader->lengthInSamples > 0, "No audio frames were rendered");
            AudioBuffer<float> buffer((int)reader->numChannels, 4096);
            double energy = 0, peak = 0; int64 samples = 0;
            for (int64 frame = 0; frame < reader->lengthInSamples; frame += 4096) {
                int n = (int)jmin((int64)4096, reader->lengthInSamples - frame);
                reader->read(&buffer, 0, n, frame, true, true);
                for (int c = 0; c < buffer.getNumChannels(); ++c) for (int i = 0; i < n; ++i) {
                    auto v = (double)buffer.getSample(c, i); require(std::isfinite(v), "Non-finite audio sample");
                    energy += v * v; peak = jmax(peak, std::abs(v)); ++samples;
                }
            }
            if (rendersSlicePads()) writeSlicePadFiles(*reader, destination.getParentDirectory(), args[8]);
            Array<var> missing;
            for (const auto& name : missingPlugins) missing.add(name);
            auto result = object({{"ok", true}, {"path", destination.getFullPathName()}, {"sampleRate", reader->sampleRate},
                {"frames", reader->lengthInSamples}, {"channels", (int)reader->numChannels}, {"bitDepth", (int)reader->bitsPerSample},
                {"floatingPoint", reader->usesFloatingPointData}, {"audioFormat", format.name},
                {"peakWorkingSetBytes", renderPeakMemory()}, {"peak", peak}, {"rms", std::sqrt(energy / jmax((int64)1, samples))},
                {"missingPlugins", missing}, {"missingPluginErrors", missingPluginErrors}});
            if (args.size() == 12)
                result.getDynamicObject()->setProperty("loudness", transcode ? exportMetadata["loudness"] : measureExportLoudness(*reader));
            finish(result);
        } catch (const std::exception& ex) { finish(object({{"ok", false}, {"error", ex.what()}})); }
    }
};
}
START_JUCE_APPLICATION(afm::App)
