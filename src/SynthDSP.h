#pragma once
// AI for Music built-in synthesizer ("afm_synth").
//
// A wavetable + virtual-analogue hybrid modelled on the feature set of the
// mature commercial synths (Serum/Vital-style wavetable oscillators with warp
// modes and unison, Synth1-style FM/ring/sync, Diva-style ladder filter):
//   * three wavetable oscillators (10 built-in morphing tables, 9 warp modes,
//     up to 16 unison voices with detune/blend/stereo width), a sub oscillator
//     and a noise generator;
//   * two filters (12/24 dB SVF modes, ladder, comb, formant) in series or parallel;
//   * four AHDSR envelopes, six LFOs (free/retrigger/one-shot, tempo sync incl. dotted/triplet, delay, rise,
//     smoothing, drawable shapes), velocity and key-tracking curves;
//   * a 16-slot modulation matrix with an auxiliary "via" source, eight macros;
//   * two warp stages per oscillator, a glide curve, and an arpeggiator (Serum 2-style feature set);
//   * a reorderable FX chain: distortion, OTT-style 3-band compressor, 3-band EQ,
//     chorus, phaser, tempo-synced delay, reverb;
//   * a high-quality mode that runs the voices at 2x and decimates with a halfband FIR.
// Every control is an automatable parameter in physical units, so the MCP
// tools can set any of them by value and the offline fixture renders the
// exact processor the host runs.
#include "BuiltinDynamicsDSP.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>

namespace afm::synth {
using builtin::ParameterSpec;

inline constexpr int oscillators = 3, filters = 2, envelopes = 4, lfos = 6, slots = 16, macros = 8;
inline constexpr int maxPolyphony = 32, extraVoices = 8, maxUnison = 16;
inline constexpr int tableCount = 10, tableFrames = 31, tableSize = 2048, tableLevels = 11;
inline constexpr int customTable = tableCount;  // the "自定义" choice: the oscillator's own user wavetable
inline constexpr int controlBlock = 16;

// New parameters go at the end of their block: settings are stored by id, but matrix sources/targets and choice
// lists are stored by index, so existing entries never move.
enum Global { master, polyphony, voiceMode, glide, bendRange, velocity, transpose, filterRouting, mpe, mpeBendRange, quality,
    glideCurve, glideMode, velocityCurve, noteCurve,
    arpOn, arpMode, arpRate, arpOctaves, arpGate, arpSwing, arpLatch, globalCount };
enum Oscillator { oscOn, oscTable, oscPosition, oscWarp, oscWarpAmount, oscOctave, oscSemi, oscFine, oscUnison,
    oscDetune, oscBlend, oscWidth, oscPhase, oscRandomPhase, oscLevel, oscPan, oscRoute, oscFmSource,
    oscWarp2, oscWarp2Amount, oscCount };
enum Sub { subOn, subShape, subOctave, subLevel, subPan, subRoute, subCount };
enum Noise { noiseOn, noiseType, noiseColor, noiseLevel, noisePan, noiseRoute, noiseCount };
enum Filter { filterOn, filterType, filterCutoff, filterResonance, filterDrive, filterKeytrack, filterEnvAmount, filterMix,
    filterFm, filterFmSource, filterCount };
enum Envelope { envAttack, envHold, envDecay, envSustain, envRelease, envCurve, envCount };
enum Lfo { lfoShape, lfoRate, lfoSync, lfoDivision, lfoMode, lfoPhase, lfoFade, lfoDelay, lfoSmooth, lfoCount };
enum Slot { slotSource, slotVia, slotTarget, slotAmount, slotCount };
enum Fx { distOn, distType, distDrive, distMix, chorusOn, chorusRate, chorusDepth, chorusMix,
    phaserOn, phaserRate, phaserDepth, phaserFeedback, phaserMix,
    delayOn, delaySync, delayTime, delayDivision, delayFeedback, delayPingPong, delayTone, delayMix,
    reverbOn, reverbSize, reverbDecay, reverbDamping, reverbMix,
    eqOn, eqLowFreq, eqLowGain, eqMidFreq, eqMidGain, eqMidQ, eqHighFreq, eqHighGain,
    compOn, compDepth, compTime, compUpward, compDownward, compGain, fxCount };
// The FX units, in their default processing order. setFxOrder() takes any permutation.
enum FxUnit { unitDist, unitComp, unitEq, unitChorus, unitPhaser, unitDelay, unitReverb, fxUnits };
using FxOrder = std::array<int, fxUnits>;
inline constexpr FxOrder defaultFxOrder{unitDist, unitComp, unitEq, unitChorus, unitPhaser, unitDelay, unitReverb};
const char* fxUnitId(int unit);  // "dist", "comp", "eq", "chorus", "phaser", "delay", "reverb"
// "eq,dist,..." (all seven ids once each) -> order; returns false and leaves `order` alone when invalid.
bool parseFxOrder(std::string_view text, FxOrder& order);
std::string formatFxOrder(const FxOrder&);

inline constexpr int oscBase = globalCount;
inline constexpr int subBase = oscBase + oscillators * oscCount;
inline constexpr int noiseBase = subBase + subCount;
inline constexpr int filterBase = noiseBase + noiseCount;
inline constexpr int envBase = filterBase + filters * filterCount;
inline constexpr int lfoBase = envBase + envelopes * envCount;
inline constexpr int macroBase = lfoBase + lfos * lfoCount;
inline constexpr int slotBase = macroBase + macros;
inline constexpr int fxBase = slotBase + slots * slotCount;
inline constexpr int parameterCount = fxBase + fxCount;
constexpr int osc(int index, Oscillator p) { return oscBase + index * oscCount + p; }
constexpr int flt(int index, Filter p) { return filterBase + index * filterCount + p; }
constexpr int env(int index, Envelope p) { return envBase + index * envCount + p; }
constexpr int lfo(int index, Lfo p) { return lfoBase + index * lfoCount + p; }
constexpr int slot(int index, Slot p) { return slotBase + index * slotCount + p; }
constexpr int fx(Fx p) { return fxBase + p; }

using Settings = std::array<float, parameterCount>;
std::span<const ParameterSpec> parameterSpecs();
const Settings& defaultSettings();
int parameterIndex(std::string_view id);  // -1 when unknown
inline constexpr auto typeName = "afm_synth";
inline constexpr auto displayName = "合成器";

// Modulation sources (matrix "source"/"via" choices, in this order).
enum Source { srcNone, srcEnv1, srcEnv2, srcEnv3, srcLfo1, srcLfo2, srcLfo3, srcLfo4, srcVelocity, srcNote,
    srcBend, srcModWheel, srcAftertouch, srcRandom, srcMacro1, srcMacro2, srcMacro3, srcMacro4, srcSlide,
    srcEnv4, srcLfo5, srcLfo6, srcMacro5, srcMacro6, srcMacro7, srcMacro8, sourceCount };
// Modulation targets (matrix "target" choices, in this order).
enum Target { tgtNone, tgtPitch,
    tgtAPitch, tgtAPosition, tgtAWarp, tgtADetune, tgtABlend, tgtAPan, tgtALevel,
    tgtBPitch, tgtBPosition, tgtBWarp, tgtBDetune, tgtBBlend, tgtBPan, tgtBLevel,
    tgtCPitch, tgtCPosition, tgtCWarp, tgtCDetune, tgtCBlend, tgtCPan, tgtCLevel,
    tgtSubLevel, tgtNoiseLevel,
    tgtF1Cutoff, tgtF1Resonance, tgtF1Drive, tgtF1Mix, tgtF2Cutoff, tgtF2Resonance, tgtF2Drive, tgtF2Mix,
    tgtLfo1Rate, tgtLfo2Rate, tgtLfo3Rate, tgtLfo4Rate,
    tgtDistDrive, tgtDistMix, tgtChorusMix, tgtPhaserMix, tgtDelayMix, tgtDelayFeedback, tgtReverbMix,
    tgtAmp, tgtPan, tgtEqMidGain, tgtCompDepth,
    tgtAWarp2, tgtBWarp2, tgtCWarp2, tgtLfo5Rate, tgtLfo6Rate, targetCount };
inline constexpr int oscTargetStride = tgtBPitch - tgtAPitch;

// Band-limited wavetables, built once and shared by every instance. Each of
// the 31 frames holds 11 mip levels; level L keeps harmonics 1..1024>>L.
class Wavetables {
public:
    static const Wavetables& get();
    const float* frame(int table, int frame, int level) const noexcept {
        return data.data() + (((size_t)table * tableFrames + (size_t)frame) * tableLevels + (size_t)level) * (tableSize + 1);
    }
    static const char* name(int table);
    // Interpolated read at frame position [0, 1] and phase [0, 1).
    float read(int table, float position, int level, float phase) const noexcept;
private:
    Wavetables();
    std::vector<float> data;
};
int mipLevel(double increment, double rate) noexcept;

// A user wavetable: 31 single cycles of 2048 samples, band-limited into the
// same 11 mip levels as the built-in tables. Immutable once built, so the
// audio thread can read one while the message thread prepares the next.
class UserWavetable {
public:
    // Any number (1..256) of single cycles of any length (16..65536); fewer than 31 are crossfaded
    // across the frame positions, more are picked evenly.
    static std::shared_ptr<const UserWavetable> fromCycles(const std::vector<std::vector<float>>& cycles, std::string name);
    // Keyframes of harmonic amplitudes (index 0 = fundamental, up to 1023 harmonics) and optional
    // phases in radians (default: sine phase); keyframes are interpolated like fromCycles.
    static std::shared_ptr<const UserWavetable> fromHarmonics(const std::vector<std::vector<float>>& amplitudes,
                                                              const std::vector<std::vector<float>>& phases, std::string name);
    enum class Import { pitched, windows };
    struct AudioReport { double frequency = 0, confidence = 0; int windowSamples = 0; bool fellBack = false; };
    // pitched: one detected period per frame, spread across the sound (frequency 0 = detect);
    // windows: consecutive windows of windowSamples (Serum-style), picked evenly.
    static std::shared_ptr<const UserWavetable> fromAudio(const float* mono, int frames, double rate, Import mode,
        int windowSamples, double frequency, std::string name, AudioReport* report = nullptr);
    // 31 x 2048 int16 cycles (level 0, peak-normalised) for project storage.
    std::vector<int16_t> encode() const;
    static std::shared_ptr<const UserWavetable> decode(const int16_t* samples, size_t count, std::string name);
    const float* frame(int frame, int level) const noexcept {
        return data.data() + ((size_t)frame * tableLevels + (size_t)level) * (tableSize + 1);
    }
    float read(float position, int level, float phase) const noexcept;
    const std::string& name() const noexcept { return label; }
private:
    std::vector<float> data;
    std::string label;
};
using UserTables = std::array<std::shared_ptr<const UserWavetable>, oscillators>;

// A drawn LFO shape (the "自定义" LFO choice): breakpoints over one cycle with a
// bend per segment; two points at the same x make a hard step. With the LFO in
// one-shot mode this is a multi-segment envelope (MSEG).
struct CurvePoint { float x, y, bend; };  // x 0..1 rising, y -1..1, bend -1..1 (0 = straight)
inline constexpr int customLfoShape = 7;
class LfoCurve {
public:
    static constexpr int resolution = 1024, maxPoints = 128;
    // Throws std::invalid_argument for fewer than 2 or more than 128 points, x outside 0..1 or falling, y/bend outside -1..1.
    static std::shared_ptr<const LfoCurve> fromPoints(std::vector<CurvePoint>);
    // n step values (-1..1) held for 1/n of a cycle each; glide 0..1 slides into the next step.
    static std::shared_ptr<const LfoCurve> fromSteps(const std::vector<float>& steps, float glide);
    float value(float phase) const noexcept {
        const auto x = std::clamp(phase, 0.0f, 1.0f) * resolution;
        const auto i = std::min(resolution - 1, (int)x);
        return table[(size_t)i] + (x - (float)i) * (table[(size_t)i + 1] - table[(size_t)i]);
    }
    const std::vector<CurvePoint>& points() const noexcept { return breakpoints; }
private:
    std::vector<CurvePoint> breakpoints;
    std::array<float, resolution + 1> table{};
};
using LfoCurves = std::array<std::shared_ptr<const LfoCurve>, lfos>;

// Microtuning: maps MIDI notes to pitches (fractional MIDI note numbers, 69 = 440 Hz).
class Tuning {
public:
    // Scala .scl text: description line, degree count, then cents (contain '.') or ratios (a/b or a);
    // the last degree is the period. rootNote plays rootFrequency and is degree 0.
    static std::shared_ptr<const Tuning> fromScala(const std::string& text, int rootNote, double rootFrequency);
    static std::shared_ptr<const Tuning> equal(int divisions, double period, int rootNote, double rootFrequency);
    double pitch(int note) const noexcept { return notes[(size_t)std::clamp(note, 0, 127)]; }
    const std::string& name() const noexcept { return label; }
    int degrees() const noexcept { return count; }
private:
    std::array<double, 128> notes{};
    std::string label;
    int count = 12;
};

// Display helper: one cycle of an oscillator at its current table/position/warp (no FM/RM source).
std::vector<float> oscillatorShape(const Settings&, int oscillator, int points, const UserWavetable* user = nullptr);

// Display helper: a steady oscilloscope view of the output. `recent` holds the newest `count` mono samples, oldest
// first. The pitch comes from a normalised-difference autocorrelation (as in YIN); the view is about two cycles
// starting at the steepest rising zero crossing of the latest period, so a held note stands still from one call to
// the next. `values` is resampled to `points` (empty when silent); hz is 0 without a clear pitch (chords, noise).
struct ScopeTrace { std::vector<float> values; float hz = 0; };
ScopeTrace scopeTrace(const float* recent, int count, double sampleRate, int points);

struct SynthContext { double bpm = 120, beat = 0; bool playing = false; };

class SynthEngine {
public:
    SynthEngine();
    ~SynthEngine();
    void prepare(double sampleRate, int maximumBlock);
    void reset() noexcept;  // silence immediately
    // channel 1..16. With MPE on, channel 1 is the master channel and 2..16 carry per-note bend, pressure and slide.
    void noteOn(int note, float velocity, const Settings&, int channel = 1) noexcept;
    void noteOff(int note, const Settings&, int channel = 1) noexcept;
    void allNotesOff() noexcept;  // release every voice
    void pitchBend(float value, int channel = 1) noexcept;
    void modWheel(float value) noexcept { wheel = juce::jlimit(0.0f, 1.0f, value); }
    void aftertouch(float value, int channel = 1) noexcept;
    void slide(float value, int channel = 1) noexcept;  // CC74
    void setTuning(std::shared_ptr<const Tuning>) noexcept;  // nullptr = 12-TET; same lifetime contract as setUserTable
    void sustainPedal(bool down, const Settings&) noexcept;
    // Audio thread, between renders. The caller keeps every table alive until the next call.
    void setUserTable(int oscillator, std::shared_ptr<const UserWavetable>) noexcept;
    void setLfoCurve(int lfo, std::shared_ptr<const LfoCurve>) noexcept;  // same contract as setUserTable
    void setFxOrder(const FxOrder&) noexcept;  // ignored unless a permutation of the seven units
    // Replaces (not adds to) the output of the given range.
    void render(float* left, float* right, int frames, const Settings&, const SynthContext&) noexcept;

    int activeVoices() const noexcept;
    // Display telemetry, from the newest voice (or the free-running LFOs when no voice sounds).
    std::array<float, envelopes> envelopeLevels() const noexcept { return telemetryEnvelopes; }
    std::array<float, lfos> lfoValues() const noexcept { return telemetryLfos; }
    std::array<float, lfos> lfoPhases() const noexcept { return telemetryPhases; }
    // Envelope stage (0 idle, 1 attack, 2 hold, 3 decay, 4 sustain, 5 release) and seconds spent in it.
    std::array<float, envelopes> envelopeStages() const noexcept { return telemetryStages; }
    std::array<float, envelopes> envelopeTimes() const noexcept { return telemetryStageTimes; }
    // Wavetable position after modulation (-1 when the oscillator is off or no voice sounds), filter cutoff in Hz.
    std::array<float, oscillators> oscillatorPositions() const noexcept { return telemetryPositions; }
    std::array<float, filters> filterCutoffs() const noexcept { return telemetryCutoffs; }
    int arpNote() const noexcept { return telemetryArpNote; }  // the note the arpeggiator is playing, -1 none
    float peak() const noexcept { return telemetryPeak; }
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    // The voice allocator behind noteOn/noteOff; with the arpeggiator on, keys go to it and it plays these.
    void startNote(int note, float velocity, const Settings&, int channel) noexcept;
    void stopNote(int note, const Settings&, int channel) noexcept;
    void arpTick(const Settings&, double beat) noexcept;
    float wheel = 0;
    std::array<float, envelopes> telemetryEnvelopes{}, telemetryStages{}, telemetryStageTimes{};
    std::array<float, lfos> telemetryLfos{}, telemetryPhases{};
    std::array<float, oscillators> telemetryPositions{-1, -1, -1};
    std::array<float, filters> telemetryCutoffs{};
    int telemetryArpNote = -1;
    float telemetryPeak = 0;
};

// Factory sounds: name, category and the parameters that differ from defaults.
struct FactorySound { const char* name; const char* category; Settings values; };
const std::vector<FactorySound>& factorySounds();
const std::vector<std::string>& factorySoundProblems();  // empty when every preset is valid

// ---------------- sound design helpers (SynthDesign.cpp) ----------------
// Offline peak (linear) of a C-major triad held 1.5 s plus a 1 s tail at 48 kHz.
float renderPeak(const Settings&, const UserTables* = nullptr);
// Sets master so renderPeak() lands at targetDb (clamped to the master range).
void balanceLevel(Settings&, float targetDb = -6, const UserTables* = nullptr);

// Constrained randomisation: amount 0..1 (1 = a new sound, small values nudge), groups to touch,
// a style that keeps envelopes, register and filter in a musical range.
enum RandomGroup : unsigned { groupOsc = 1, groupFilter = 2, groupEnv = 4, groupLfo = 8, groupMatrix = 16, groupFx = 32,
    groupVoice = 64, allRandomGroups = 127 };
enum class RandomStyle { any, bass, lead, pad, pluck, keys, fx };
struct RandomOptions { float amount = 1; unsigned groups = allRandomGroups; RandomStyle style = RandomStyle::any; uint32_t seed = 1; };
Settings randomize(const Settings& current, const RandomOptions&, const UserTables* = nullptr);

// Sound matching: searches oscillator, filter and envelope settings so one held note resembles the
// target recording (spectral shape over time + loudness contour, pitch-normalised to the detected note).
struct MatchOptions { int evaluations = 2000; int note = -1; double maxSeconds = 3; int threads = 0; uint32_t seed = 1; };
struct MatchProgress { std::atomic<float> progress{0}, distance{-1}; std::atomic<bool> cancel{false}; };
struct MatchResult {
    Settings settings{};
    float distance = 0, startDistance = 0;
    int note = 60, evaluations = 0;
    double frequency = 0, cents = 0, holdSeconds = 0;  // holdSeconds: how long the key is held to sound like the target
    std::string seed;  // the factory sound (or "初始化") the search started from
};
// Throws std::invalid_argument for silent or too-short audio.
MatchResult matchSound(const float* mono, int frames, double rate, const MatchOptions&, MatchProgress* = nullptr);
// The matcher's distance between a target recording and a patch playing `note` (lower is closer), key held
// for holdSeconds (<= 0: the matcher's own estimate).
float matchDistance(const float* mono, int frames, double rate, const Settings&, int note, double holdSeconds = -1);
}
