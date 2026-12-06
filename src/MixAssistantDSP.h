#pragma once
#include "BuiltinAnalysisDSP.h"
#include "BuiltinDynamicsDSP.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace afm::mix {

using ProgressCallback = std::function<void(double progress, const juce::String& message)>;

inline constexpr int kSpectralBandCount = 6;

enum class TrackRole {
    autoDetect,
    vocal,
    kick,
    bass,
    snare,
    drums,
    keys,
    guitar,
    pad,
    synth,
    fx,
    bus,
    master
};

enum class MixGoal {
    balanced,
    vocalFocus,
    bright,
    warm,
    punchy,
    wide
};

const char* roleId(TrackRole role) noexcept;
const char* roleDisplayName(TrackRole role) noexcept;
TrackRole parseRole(const juce::String& text);

const char* goalId(MixGoal goal) noexcept;
const char* goalDisplayName(MixGoal goal) noexcept;
MixGoal parseGoal(const juce::String& text);

struct ResonancePeak {
    double frequencyHz = 1000.0;
    double prominenceDb = 0.0;
    double persistence = 0.0;
    double suggestedQ = 4.0;
    double suggestedCutDb = 0.0;
};

struct TrackMetrics {
    double durationSeconds = 0.0;
    double integratedLufs = -120.0;
    double shortTermMedianLufs = -120.0;
    double shortTermP95Lufs = -120.0;
    double momentaryMaxLufs = -120.0;
    double lraLu = 0.0;
    double truePeakDbTp = -120.0;
    double samplePeakDbFs = -120.0;
    double activeRmsDbFs = -120.0;
    double dutyCycle = 0.0;
    double crestFactorDb = 0.0;
    double plrDb = 0.0;
    double noiseFloorDbFs = -120.0;
    double dcOffset = 0.0;
    int clippedSamples = 0;
    bool silent = true;
    bool sparse = false;

    // Normalized 6-band spectral energy relative to broadband active energy (dB):
    // [0] sub 20-60 Hz, [1] bass 60-160 Hz, [2] lowMid 160-500 Hz,
    // [3] mid 500-2000 Hz, [4] presence 2000-6000 Hz, [5] air 6000-18000 Hz.
    std::array<double, kSpectralBandCount> bandRelDb{-60, -60, -60, -60, -60, -60};
    std::array<double, kSpectralBandCount> bandAbsDb{-120, -120, -120, -120, -120, -120};
    std::array<double, kSpectralBandCount> bandSideToMidDb{-60, -60, -60, -60, -60, -60};
    double spectralCentroidHz = 0.0;
    double spectralTiltDbPerOct = 0.0;

    double sideToMidDb = -60.0;
    double lrBalanceDb = 0.0;
    double stereoCorrelation = 1.0;
    double lowMonoCorrelation = 1.0;
    double lowMonoDropDb = 0.0;

    std::vector<ResonancePeak> resonances;
};

struct AnalysisSegment {
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    juce::String kind; // "fit" or "holdout"
    double activityDb = -120.0;
};

struct MaskingConflict {
    juce::String maskerTrackId;
    juce::String maskerTrackName;
    juce::String maskedTrackId;
    juce::String maskedTrackName;
    int bandIndex = 2;
    double centerFrequencyHz = 300.0;
    double severity = 0.0;
    double cooccurrence = 0.0;
    bool dynamicConflict = false;
    juce::String summary;
};

struct LowEndPhaseReport {
    juce::String anchorTrackId;
    juce::String anchorTrackName;
    juce::String targetTrackId;
    juce::String targetTrackName;
    int sharedEvents = 0;
    double zeroLagCorrelation = 0.0;
    double bestLagMs = 0.0;
    double bestCorrelation = 0.0;
    double eventAgreement = 0.0;
    double polarityFlipGainDb = 0.0;
    bool recommendPolarityFlip = false;
    bool variablePitchPhase = false;
    juce::String summary;
};

struct SendSnapshot {
    juce::String returnId;
    juce::String returnName;
    double db = -18.0;
    bool preFader = false;
    bool enabled = true;
    bool automated = false;
    int sharedSenderCount = 1;
};

struct TrackSolveInput {
    juce::String trackId;
    juce::String name;
    juce::String kind = "audio"; // audio, instrument, group, return
    juce::String outputRoute = "master";
    TrackRole requestedRole = TrackRole::autoDetect;

    double gainDb = 0.0;
    double pan = 0.0;
    bool polarityInverted = false;
    bool gainAutomated = false;
    bool panAutomated = false;
    bool frozen = false;
    bool vcaControlled = false;
    bool canInsertPlugins = true;

    juce::String existingEqId;
    builtin::AnalysisValues existingEqValues = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
    bool eqAutomatedOrMacro = false;

    juce::String existingGateId;
    builtin::Values existingGateValues = builtin::defaultValues(builtin::DynamicsKind::gate);
    bool gateAutomatedOrMacro = false;

    juce::String existingMultibandId;
    builtin::Values existingMultibandValues = builtin::defaultValues(builtin::DynamicsKind::multiband);
    bool multibandAutomatedOrMacro = false;

    juce::String existingSaturatorId;
    builtin::Values existingSaturatorValues = builtin::defaultValues(builtin::DynamicsKind::saturator);
    bool saturatorAutomatedOrMacro = false;

    // An existing compressor or de-esser on the track means the assistant does not add another one.
    juce::String existingCompressorId;
    bool compressorAutomatedOrMacro = false;
    juce::String existingDeesserId;
    bool deesserAutomatedOrMacro = false;

    std::vector<SendSnapshot> sends;

    // Stereo post-insert, pre-fader buffer at sampleRate.
    juce::AudioBuffer<float> preFaderAudio;
};

struct MasterSolveInput {
    double gainDb = 0.0;
    bool gainAutomated = false;
    bool canInsertPlugins = true;

    juce::String existingEqId;
    builtin::AnalysisValues existingEqValues = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
    bool eqAutomatedOrMacro = false;

    juce::String existingMultibandId;
    builtin::Values existingMultibandValues = builtin::defaultValues(builtin::DynamicsKind::multiband);
    bool multibandAutomatedOrMacro = false;

    juce::String existingLimiterId;
    builtin::Values existingLimiterValues = builtin::defaultValues(builtin::DynamicsKind::limiter);
    bool limiterAutomatedOrMacro = false;

    // Optional rendered current master mix (pre-master-inserts or full mix) to preserve return/bus residuals.
    juce::AudioBuffer<float> currentMasterAudio;
    // Residual audio from return tracks / external busses not represented as direct master-routed tracks.
    juce::AudioBuffer<float> residualAudio;
};

// A return track already in the project, and whether it hosts a reverb or a delay.
struct ReturnSolveInfo {
    juce::String returnId;
    juce::String name;
    bool reverb = false;
    bool delay = false;
};

struct MixSolveRequest {
    double sampleRate = 48000.0;
    double startSeconds = 0.0;
    juce::String projectRevision;
    juce::String sourceFingerprint;
    juce::String referenceFingerprint;
    juce::String tapPosition = "post_insert_pre_fader";

    MixGoal goal = MixGoal::balanced;
    std::optional<double> targetLoudnessLufs;
    double ceilingDbTp = -1.0;
    int maxEvaluations = 256;
    uint32_t seed = 20261114u;

    std::vector<TrackSolveInput> tracks;
    MasterSolveInput master;
    std::vector<ReturnSolveInfo> returns;

    bool hasReference = false;
    juce::String referenceName;
    juce::AudioBuffer<float> referenceAudio;
    double referenceSampleRate = 48000.0;
};

struct MixParameterChange {
    juce::String changeId;
    juce::String groupId;
    juce::String trackId;
    juce::String trackName;
    juce::String actionKind;   // track_polarity, track_gain, track_pan, send_level, insert_builtin, plugin_param, create_return
    juce::String category;     // phase, gain_staging, eq, masking, resonance, dynamics, spatial, mastering
    juce::String deviceType;   // afm_spectral_eq, afm_gate, afm_compressor, afm_deesser, afm_multiband, afm_saturator, afm_limiter
    juce::String deviceId;     // existing plugin ID or empty if inserted by groupId
    juce::String returnId;     // for send_level
    juce::String parameterId;
    juce::String parameterName;
    juce::String unit;
    double beforeValue = 0.0;
    double afterValue = 0.0;
    juce::String beforeText;
    juce::String afterText;
    double confidence = 0.8;
    double objectiveDelta = 0.0;
    juce::String evidence;
};

struct PrunedCandidate {
    juce::String trackId;
    juce::String trackName;
    juce::String description;
    double fitDelta = 0.0;
    double holdoutDelta = 0.0;
    juce::String reason;
};

struct TrackDiagnosticReport {
    juce::String trackId;
    juce::String trackName;
    juce::String kind;
    TrackRole detectedRole = TrackRole::autoDetect;
    bool roleUserConfirmed = false;
    double roleConfidence = 0.5;
    TrackMetrics before;
    TrackMetrics after;
    std::vector<juce::String> warnings;
};

struct AuditionCompensation {
    double matchedLufs = -16.0;
    double beforeGainDb = 0.0;
    double afterGainDb = 0.0;
    double referenceGainDb = 0.0;
    double commonHeadroomTrimDb = 0.0;
};

struct ObjectiveBreakdown {
    double spectral = 0.0;
    double dynamics = 0.0;
    double spatial = 0.0;
    double masking = 0.0;
    double regularization = 0.0;
    double complexity = 0.0;
    double limiterPenalty = 0.0;
    double total = 0.0;
};

struct MixSolveOutput {
    MixGoal goal = MixGoal::balanced;
    double sampleRate = 48000.0;
    double startSeconds = 0.0;
    double durationSeconds = 0.0;
    juce::String tapPosition = "post_insert_pre_fader";
    juce::String projectRevision;
    juce::String sourceFingerprint;
    juce::String referenceFingerprint;
    uint32_t seed = 0;

    int candidateEvaluations = 0;
    int maxEvaluations = 256;
    double limiterMaxReductionDb = 0.0;

    bool hasReference = false;
    juce::String referenceName;
    TrackMetrics referenceMetrics;
    bool arrangementMismatchWarning = false;
    juce::String arrangementMismatchReason;

    std::vector<AnalysisSegment> segments;
    std::vector<TrackDiagnosticReport> trackReports;
    std::vector<MaskingConflict> maskingConflicts;
    std::vector<LowEndPhaseReport> lowEndPhaseReports;
    std::vector<juce::String> globalWarnings;

    TrackMetrics beforeMaster;
    TrackMetrics afterMaster;
    TrackMetrics beforeFit;
    TrackMetrics afterFit;
    TrackMetrics beforeHoldout;
    TrackMetrics afterHoldout;

    ObjectiveBreakdown fitBeforeObjective;
    ObjectiveBreakdown fitAfterObjective;
    ObjectiveBreakdown holdoutBeforeObjective;
    ObjectiveBreakdown holdoutAfterObjective;
    bool holdoutImprovedOrNeutral = true;

    AuditionCompensation audition;
    std::vector<MixParameterChange> changes;
    std::vector<PrunedCandidate> pruned;

    juce::AudioBuffer<float> beforeMixAudio;
    juce::AudioBuffer<float> afterMixAudio;
    juce::AudioBuffer<float> referenceMatchedAudio;
};

TrackMetrics measureAudio(const juce::AudioBuffer<float>& buffer, double sampleRate, bool findResonances = true);
std::pair<TrackRole, double> classifyTrackRole(const juce::String& name, const juce::String& kind, const TrackMetrics& metrics);
std::vector<AnalysisSegment> selectRepresentativeSegments(const juce::AudioBuffer<float>& mixBuffer, double sampleRate);
std::vector<MaskingConflict> analyzeDirectionalMasking(
    const std::vector<const juce::AudioBuffer<float>*>& trackBuffers,
    const std::vector<juce::String>& trackIds,
    const std::vector<juce::String>& trackNames,
    const std::vector<TrackRole>& roles,
    double sampleRate);
std::vector<LowEndPhaseReport> analyzeLowEndPhase(
    const std::vector<const juce::AudioBuffer<float>*>& trackBuffers,
    const std::vector<juce::String>& trackIds,
    const std::vector<juce::String>& trackNames,
    const std::vector<TrackRole>& roles,
    double sampleRate);

MixSolveOutput solveMixPlan(const MixSolveRequest& request, const ProgressCallback& progress = {});
juce::var serializeMixPlan(const MixSolveOutput& output);

} // namespace afm::mix
