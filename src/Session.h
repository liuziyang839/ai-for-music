#pragma once
#include <tracktion_engine/tracktion_engine.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <deque>
#include <future>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

namespace afm {
namespace te = tracktion;
using juce::String;
using juce::var;
var object(std::initializer_list<std::pair<juce::Identifier, var>> fields);
void require(bool condition, const String& message);
class TransientAnalysis;
class MidiRecall;
class AudioTestTone;
class ProjectRecovery;
class AutomationModes;
class MidiMapping;
class MidiControllers;
class BuiltinContinuity;
class AiPlayers;
struct PitchPublication;
struct MixAssistantState;
struct LibraryScan;
struct SampleLibrary;
namespace sampleEditor { struct RenderJob; }
struct TempoPoint;
struct MeterPoint;

class Session : private juce::Timer, private te::TransportControl::Listener,
                private juce::ValueTree::Listener, private juce::ChangeListener, private te::SelectableListener {
public:
    explicit Session(juce::File workspace, bool audioDevices = true, bool initialiseProject = true,
                     juce::File settingsDirectory = {}, juce::File startupProject = {});
    ~Session();
    var execute(const String& method, const var& params);
    enum class Source { ui, ai };
    var request(const var& envelope, Source source = Source::ai);
    static bool isReadOnly(const String& method);
    var snapshot();
    // Independent stream revision: command revisions do not cover devices/jobs/native edits.
    var syncState(juce::int64 baseRevision = -1);
    var transportSnapshot() const;
    te::Edit& monitoredEdit() const;
    /** Live recording view for the meters stream: armed tracks' input peaks, the capture start, notes played so far. */
    var recordingMeters();
    juce::Array<te::InputDevice*> availableInputs() const;
    std::function<void(const var&)> onActivity, onQuitRequested, onStemModelProgress;
    std::function<void()> onQuitConfirmed;
    // Test-device callbacks quiesce the hosted callback before replacing an Edit.
    std::function<void()> onEditWillChange, onEditDidChange;
    bool aiEndpoint = false;
    std::unique_ptr<MidiMapping> midiMapping;
    std::unique_ptr<MidiControllers> midiControllers;
    std::unique_ptr<BuiltinContinuity> builtinContinuity;
    std::unique_ptr<AiPlayers> aiPlayers;
    void newProject(const var& = {});
    void openProject(juce::File manifest, const var& = {});
    void initialiseScratch();
    bool projectDirty() const;
    bool isScratch() const { return projectManifest == juce::File(); }
    void resolveUnsaved(const var&);
    var projectState() const;
    var executeProject(const String&, const var&);
    var executeProjectStorage(const String&, const var&);
    void save();
    bool isRequestActive() const noexcept { return requestActive; }
    void prepareForShutdown(const var& = {});
    var recoveryStatus() const;
    void finishRecording(bool keepPlaying = false);
    void saveAs(juce::File folder, bool collectExternal = false);
    void captureNativeParameterState(bool requireFreshCheckpoint = false);
    void restoreNativeParameterState(te::Plugin* instance = nullptr);
    te::AudioTrack* track(const String& id) const;
    te::MidiClip* midiClip(const String& id) const;
    te::Clip* clip(const String& id) const;
    te::Clip* sceneClip(const String&) const;
    te::Plugin* plugin(const String& id) const;
    var jobStatus(const String& id);
    void describeSampleJob(const String&, juce::DynamicObject&) const;
    var executeLibrary(const String&, const var&);
    SampleLibrary& sampleLibrary();
    var executePattern(const String&, const var&);
    var executeScenes(const String&, const var&, bool liveDrumPlacement = false);
    te::Engine engine;
    std::unique_ptr<te::Edit> edit;
    juce::File root, projectFolder, projectManifest;
    juce::int64 revision = 0;
    int notePreviewGeneration = 0; // bumped on release so delayed first notes cannot hang
private:
    friend class MidiMapping;
    friend class MidiControllers;
    var snapshotHeader(double length, bool incremental = false);
    void attachStateListeners();
    void detachStateListeners();
    void markStateDirty(juce::ValueTree, bool structure = false);
    void updatePluginCrashHistory(te::ExternalPlugin&);
    std::map<String, juce::AudioPluginInstance*> pendingIsolationReloads;
    std::vector<std::shared_ptr<void>> recoveryExportPins;
    void collectIsolationReloads();
    struct LiveGesture {
        te::Plugin::Ptr owner;
        te::Modifier::Ptr modulator;
        te::Track::Ptr track;
        te::AutomatableParameter::Ptr parameter;
        te::AutomatableParameter::ModifierAssignment::Ptr assignment;
        String method, field, staticProperty, settingName;
        double minValue = 0, maxValue = 1;
        float before = 0, finalValue = 0;
    };
    std::map<String, std::vector<LiveGesture>> liveGestures;
    struct DrumSaveBurst {
        String id;
        juce::int64 revision = -1;
        double at = 0;
        const juce::UndoableAction* tail = nullptr;
    } drumSaveBurst;
    struct SampleUpload { juce::File file; juce::int64 bytes = 0, received = 0; };
    std::map<String, SampleUpload> sampleUploads;
    std::unique_ptr<AutomationModes> automationModes;
    LiveGesture resolveLiveTarget(const var&);
    var executeLiveParameter(const var&, const LiveGesture* resolved = nullptr);
    var executeVca(const String&, const var&);
    bool requestActive = false;
    bool workingDirty = false;
    juce::Time savedUndoTime, savedRedoTime;
    int savedUndoUnits = 0;
    void resetProjectDirty();
    void removeScratch(const juce::File&);
    bool isolationInitialHistoryPending = true;
    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded(juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved(juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeChildOrderChanged(juce::ValueTree&, int, int) override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void pollStateSources();
    void selectableObjectChanged(te::Selectable*) override;
    void selectableObjectAboutToBeDeleted(te::Selectable*) override;
    std::set<te::Plugin*> observedPlugins;
    bool syncPluginsDirty = true;
    juce::ValueTree observedState;
    bool syncReset = true, syncTopology = true, syncHeaderDirty = true;
    bool syncGlobalsDirty = true;
    juce::int64 syncRevision = 0, syncedCommandRevision = -1;
    std::set<String> dirtyTracks, dirtyClips, dirtyClipLists;
    struct CachedTrack { te::AudioTrack* source = nullptr; int index = 0; var value; juce::Array<var> clipOrder; };
    struct CachedClip { te::Clip* source = nullptr; String trackId; var value; double end = 0; };
    std::map<String, CachedTrack> syncTracks;
    std::map<String, CachedClip> syncClips;
    std::multiset<double> syncEnds;
    juce::Array<var> syncTrackOrder;
    var syncHeader, syncLastPatch, syncSourceStamp;
    struct Job;
    var executeRecovery(const String&, const var&);
    void updateAutosave();
    std::unique_ptr<ProjectRecovery> recovery;
    double nextAutosave = 0;
    juce::int64 autosavedRevision = -1, autosavedChange = -1;
    bool autosaveEnabled = true;
    double autosaveSeconds = 120;
    int autosaveVersions = 10;
    var executeAudioDevice(const String&, const var&);
    void refreshAudioDevices();
    bool audioDevicesInitialised = false;
    std::unique_ptr<AudioTestTone> audioTestTone;
    var executeClips(const String&, const var&);
    var executeRange(const String&, const var&);
    std::shared_ptr<const struct RangeClipboard> rangeClipboard;
    var executePlugins(const String&, const var&);
    var executeAutomation(const String&, const var&);
    var executeFolders(const String&, const var&);
    var executeRecording(const String&, const var&);
    var executeTakes(const String&, const var&);
    var executeMidiTakes(const String&, const var&);
    void prepareMidiRecall();
    void collectMidiRecall();
    var executeMidiRecall(const String&, const var&);
    std::shared_ptr<MidiRecall> midiRecall;
    var executeTrackVersions(const String&, const var&);
    var executeTrackMacros(const String&, const var&);
    var executeModulators(const String&, const var&);
    var executeParallelRacks(const String&, const var&);
    var executeArticulations(const String&, const var&);
    void stopMidiTakePreview();
    String midiCycleMode() const;
    void adoptAudioTakes(te::AudioTrack&, te::WaveAudioClip&, double captureSeconds, bool keepCurrent = false);
    void applyAudioPunch(te::WaveAudioClip&, te::TimeRange);
    void restoreLegacyTakes();
    void recordingStarted(te::SyncPoint, std::optional<te::TimeRange>) override;
    void recordingStopped(te::SyncPoint, bool discard) override;
    void recordingFinished(te::InputDeviceInstance&, te::EditItemID, const te::Clip::Array&) override;
    void stopRecordingPass();
    // Logic-style: with no armed track, transport.record {trackId} arms the selected track for this pass only
    // (default input, outside undo) and the timer disarms it once recording ends.
    String autoArmedTrackId;
    void releaseAutoArm();
    double recordStartBeat = -1;
    double recordStartWall = 0;
    /** Where the transport was when Record was pressed; once the take has stopped (and the transport with it) the
     *  playhead goes back there, like Logic/Cubase, unless the global "return after recording" setting is off. */
    double recordReturnBeat = -1;
    void returnAfterRecording();
    var recordingSettingsSnapshot() const;
    void applyRecordingSettings();
    var liveRecordedNotes(const juce::Array<te::AudioTrack*>&, double startBeat, double startWall);
    /** Input-device level taps for recordingMeters (one client per measurer, removed with the session). */
    struct InputLevelTap {
        explicit InputLevelTap(te::LevelMeasurer& m) : measurer(&m) { m.addClient(client); }
        ~InputLevelTap() { if (measurer) measurer->removeClient(client); }
        juce::WeakReference<te::LevelMeasurer> measurer;
        te::LevelMeasurer::Client client;
    };
    std::map<te::LevelMeasurer*, std::unique_ptr<InputLevelTap>> recordingInputClients;
    int countInBars() const;
    var countInSnapshot() const;
    bool countInActive() const;
    void updatePunch();
    void clearPunchPostRoll();
    String punchPhase() const;
    var punchSnapshot() const;
    struct PunchSettings {
        bool enabled, countIn, layerMidi;
        double startBeat, endBeat;
        int preRollBars, postRollBars;
    };
    PunchSettings punchSettings() const;
    var setPunch(const var&);
    void stopTakePreview();
    var executeSampleEditor(const String&, const var&);
    void startSamplePlayback(std::unique_ptr<juce::AudioFormatReader>, int start, int end, bool loop, juce::File temporary);
    void stopSampleJobs();
    void updateSampleJob(Job&);
    bool isSampleJob(const String&) const;
    var cancelSampleJob(const String&);
    var executeRouting(const String&, const var&);
    var executeCueMix(const String&, const var&);
    var executeMonitor(const String&, const var&);
    var executeMixerSnapshots(const String&, const var&);
    var executeChannelStrip(const String&, const var&);
    var executeMatchEq(const String&, const var&);
    String cueListen;
    var setInstrumentOutputs(const var&);
    var executePluginState(const String&, const var&);
    var executePresets(const String&, const var&);
    var executeSongMap(const String&, const var&);
    var executeBatch(const var&);
    var executeTomiExport(const var&);
    var executeTempo(const String&, const var&);
    var executeSmartTempo(const String&, const var&);
    void collectSmartTempo();
    std::vector<std::pair<juce::ValueTree, String>> pendingSmartTempo;
    var executeArrangement(const String&, const var&);
    var executeChain(const String&, const var&);
    var chainPlan(const String&);
    std::unique_ptr<te::Edit> makeChainEdit(const String&, const juce::File&, te::Edit::EditRole, var& plan);
    void writeChainSnapshot(const String&, const juce::File&);
    var chainPlaybackSnapshot() const;
    void stopChainPlayback(bool restoreSource = true);
    var executeWarp(const String&, const var&);
    var executeTransients(const String&, const var&);
    var executeGroove(const String&, const var&);
    var startSlicePads(te::WaveAudioClip&, const var& plan);
    void collectSlicePads(Job&, const var&);
    void cleanSlicePadFiles(Job&);
    std::unique_ptr<TransientAnalysis> transientAnalysis;
    var executeHarmony(const String&, const var&);
    var executeDrumRack(const String&, const var&);
    var executeDrumPattern(const String&, const var&);
    void playPendingDrumAudition();
    struct DrumAudition {
        te::EditItemID trackId;
        int note, velocity;
        int64_t afterSample;
        double expires;
    };
    std::optional<DrumAudition> pendingDrumAudition;
    var sceneLibrarySnapshot() const;
    var scenePlaybackSnapshot() const;
    void returnSceneTracks(te::AudioTrack* only = nullptr);
    void collectSceneCapture(bool finish = false);
    var writeSceneCapture(const var&);
    struct SceneCapture {
        struct Cell {
            String trackId;
            juce::ValueTree state;
            std::shared_ptr<te::LaunchHandle> handle;
            double length, offset;
            std::vector<te::BeatRange> runs;
        };
        bool active = true;
        double start = 0, end = 0;
        int count = 0;
        String error;
        std::vector<Cell> cells;
        te::tempo::Sequence tempo;
    };
    std::optional<SceneCapture> sceneCapture;
    void assignInput(te::AudioTrack&, const String&, bool undoable = true);
    void enableMidiInputs();
    void restoreInputAssignments();
    void queueNativeParameterRestore(te::Plugin&);
    var startJob(const String&, const var&);
    var executeAnalysis(const String&, const var&);
    var executeSongEdit(const String&, const var&);
    void previewSong(Job&);
    void applyPerformanceTempo(te::Clip&, const String&, const std::vector<TempoPoint>&, const std::vector<MeterPoint>&);
    var executeSeparation(const String&, const var&);
    void updateSeparation(Job&);
    void stopSeparation(Job&);
    void cleanSeparation(Job&);
    void updateSeparationPolicy();
    void updateStemModelDownload(Job&);
    void cleanStemModelDownload(Job&);
    struct StemModelDownload {
        juce::File directory;
        var progress;
    };
    struct SeparationJob {
        std::unique_ptr<juce::ChildProcess> worker;
        juce::File directory, project, source, snapshot, destination;
        juce::ValueTree projectState, clipState;
        String clipId, stateXml;
        var config, progress;
        juce::int64 size=0, modified=0;
        juce::int64 policyRevision=0, policyPublishedTicks=0;
        bool preparing=true, cancelled=false;
        int realtime=-1;
    };
    var executePitch(const String&, const var&);
    void updatePitch(Job&);
    void cleanPitch(Job&);
    struct PitchJob {
        juce::ValueTree projectState, clipState;
        juce::File directory, source, output, project;
        String method, clipId, sourceReference, version, expectedVersion;
        juce::int64 size = 0, modified = 0;
        std::shared_ptr<PitchPublication> publication;
        bool cancelled = false, deferred = false;
    };
    bool updateAnalysis(Job&);
    void stopAnalysis(Job&);
    struct AnalysisJob {
        std::unique_ptr<juce::ChildProcess> worker;
        juce::File configFile, progressFile, cancelFile, source;
        juce::ValueTree projectState;
        var sourceInfo, progress;
        String clipId, method, mode;
        juce::int64 size = 0, modified = 0;
        double first = 0, end = 0, start = 0;
        bool cancelled = false;
    };
    var executeMixAssistant(const String&, const var&);
    void updateMixJob(Job&);
    void stopMixJob(Job&);
    void stopMixAudition();
    var mixAuditionSnapshot() const;
    std::shared_ptr<MixAssistantState> mixAssistant;
    struct MixJob {
        std::unique_ptr<juce::ChildProcess> worker;
        juce::File directory, snapshotFile, configFile, progressFile, cancelFile;
        juce::int64 expectedRevision = 0;
        String sourceFingerprint, referenceFingerprint;
        bool cancelled = false;
    };
    var startStemExport(const var&);
    var cancelExport(const String&);
    var startTrackRender(const String&, const var&);
    var unfreezeTrack(te::AudioTrack&);
    bool startTrackRenderWorker(Job&);
    void collectTrackRender(Job&, const var&);
    void cleanTrackRenderFiles(Job&);
    void restoreArchivedPlugins(const juce::Array<te::EditItemID>&);
    bool isFreezing(const te::AudioTrack&) const;
    var audioPeaks(const var&);
    var filePeaks(const juce::File&, double fromSeconds, double speed, const std::vector<double>& edges,
                  const String& gridKey, std::optional<te::TimeRange> sourceRange = {}, const String& channels = "stereo", bool reversed = false, bool inverted = false);
    void timerCallback() override;
    void updateJob(Job&);
    void startScanWorker(Job&);
    void collectScan(Job&, const var&);
    bool startStemWorker(Job&);
    void collectStem(Job&, const var&);
    void cleanStemFiles(Job&);
    void prepareEdit();
    void replaceEdit(const std::function<std::unique_ptr<te::Edit>()>&);
    String projectId;
    std::unique_ptr<te::Edit::UndoTransactionInhibitor> commandTransactions;
    struct StemTarget {
        String id, name, kind, fileName;
    };
    struct StemBatch {
        juce::File stage, destination;
        String mode;
        var rangeMarker, playbackOrder;
        double startBeat = 0, endBeat = 0, tailSeconds = 0, startSeconds = 0, seconds = 0;
        int sampleRate = 48000, bitDepth = 32;
        String audioFormat, workerOptions;
        bool floatingPoint = true;
        juce::int64 frames = 0;
        std::vector<StemTarget> targets;
        juce::Array<var> files;
        bool cancelled = false;
    };
    struct TrackRender {
        struct Target {
            te::EditItemID trackId;
            juce::File stage, destination;
            var rendered;
        };
        juce::File project;
        std::vector<Target> targets;
        size_t currentTarget = 0;
        te::EditItemID trackId;
        String mode, trackName;
        juce::int64 revision = 0;
        double startSeconds = 0, seconds = 0, tailSeconds = 0;
        int sampleRate = 48000;
        bool freeze = false, muteSource = false, cancelled = false;
        juce::ValueTree nativeChunks{"AFM_CHUNKS"};
    };
    struct SlicePads {
        juce::File project, source, stage, destination;
        String sourceClipId, sourceVersion, name;
        var plan;
        juce::int64 revision = 0;
        bool cancelled = false;
    };
    struct Job {
        String id, kind;
        juce::ChildProcess process;
        juce::File resultFile, snapshotFile, outputFile;
        var result;
        bool collected = false;
        bool folderScan = false;
        String rescanKey;
        bool skipBlockedScan = false;
        juce::StringArray scanPaths;
        int scanIndex = 0, added = 0;
        juce::Array<var> failed, unsupported;
        std::unique_ptr<StemBatch> stems;
        std::unique_ptr<TrackRender> trackRender;
        std::unique_ptr<SlicePads> slicePads;
        std::unique_ptr<AnalysisJob> analysis;
        std::unique_ptr<SeparationJob> separation;
        std::unique_ptr<StemModelDownload> stemModelDownload;
        std::unique_ptr<PitchJob> pitch;
        std::unique_ptr<MixJob> mix;
        std::shared_ptr<LibraryScan> libraryScan;
        std::shared_ptr<sampleEditor::RenderJob> sampleRender;
        double started = juce::Time::getMillisecondCounterHiRes();
    };
    std::vector<std::unique_ptr<Job>> jobs;
    std::unique_ptr<SampleLibrary> library;
    void updateLibraryScan(Job&);
    bool libraryJob(const String&) const;
    var cancelLibraryScan(const String&);
    struct PeakFile {
        juce::int64 size = 0, modified = 0;
        double sampleRate = 0;
        int channels = 0;
        juce::int64 frames = 0;
        // Exact source min/max at 256-sample resolution; partial bins read on demand.
        std::vector<std::pair<float, float>> bins;
        std::map<String, var> ranges;
    };
    std::map<String, PeakFile> peakCache;
    std::map<String, var> samplePeakCache;
    std::map<String, String> sampleRenderErrors;
    std::set<String> seenMidiInputs;
    std::set<String> pendingNativeRestores;
    std::set<te::EditItemID> clipsBeforeCycle;
    std::optional<te::TimeRange> recordingCycle;
    struct PunchCapture {
        te::TimeRange range;
        te::TimePosition stopAt, flushAt;
        bool layerMidi;
        te::Clip::Array clips;
    };
    std::optional<PunchCapture> punchCapture;
    std::optional<te::TimePosition> punchPostRollEnd;
    te::TimePosition chordPadsRecordStart;
    te::Clip::Array chordPadsRecordedClips;
    String recordingNotice;
    juce::TimeSliceThread takePreviewThread{"Take preview"};
    juce::AudioTransportSource takePreview;
    juce::AudioSourcePlayer takePreviewPlayer;
    std::unique_ptr<juce::AudioFormatReaderSource> takePreviewSource;
    var takePreviewState;
    bool samplePreviewActive = false;
    juce::File samplePreviewFile;
    struct MidiTakePreview {
        te::TimePosition restorePosition;
        var state;
    };
    std::optional<MidiTakePreview> midiTakePreview;
    struct ChainPlayback {
        std::unique_ptr<te::Edit> edit;
        var plan;
        bool sourceContextWasActive;
    };
    std::optional<ChainPlayback> chainPlayback;
    bool inputRestorePending = false;
    juce::int64 presetLibraryRevision = 0;
    std::deque<std::pair<String, std::pair<String, var>>> responses;
};
}
