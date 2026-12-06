#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <span>
#include <vector>
#include <atomic>
#include <memory>

namespace afm::builtin {
enum class DynamicsKind { limiter, gate, saturator, multiband, compressor, deesser, transient, imager, reverb,
    delay, modulation, utility, dynamicEq, convolution, amp, tape, autoFilter, tremolo, lofi };
inline constexpr DynamicsKind allDynamicsKinds[]{DynamicsKind::limiter, DynamicsKind::gate, DynamicsKind::saturator,
    DynamicsKind::multiband, DynamicsKind::compressor, DynamicsKind::deesser, DynamicsKind::transient,
    DynamicsKind::imager, DynamicsKind::reverb, DynamicsKind::delay, DynamicsKind::modulation,
    DynamicsKind::utility, DynamicsKind::dynamicEq, DynamicsKind::convolution, DynamicsKind::amp, DynamicsKind::tape,
    DynamicsKind::autoFilter, DynamicsKind::tremolo, DynamicsKind::lofi};

struct ParameterSpec {
    const char* id;
    const char* name;
    float minimum, maximum, initial, step = 0;
    const char* unit = "";
    const char* choices = "";
};

enum LimiterParameter { ceiling, inputGain, limiterRelease, autoRelease, limiterLookahead, truePeak, stereoLink };
enum GateParameter { threshold, hysteresis, gateAttack, hold, gateRelease, range, gateLookahead, highpass, lowpass, listen, duck };
enum SaturatorParameter { curve, drive, bias, mix, output, autoGain, oversampling };
enum MultibandParameter { bandCount, crossover1, crossover2, crossover3, firstBand };
enum BandParameter { downThreshold, downRatio, upThreshold, upRatio, bandAttack, bandRelease, bandGain, solo, bypass, bandParameterCount };
enum CompressorParameter { compThreshold, compRatio, compKnee, compAttack, compRelease, compAutoRelease, compMakeup,
    compAutoMakeup, compDetector, compHighpass, compLink, compMix, compListen };
enum DeesserParameter { deFrequency, deThreshold, deRange, deRelease, deMode, deListen };
enum TransientParameter { trAttack, trSustain, trOutput };
enum ImagerParameter { imWidth, imMonoBelow, imOutput };
// The first nine are the classic set (other DSP, e.g. the synth's FX reverb, fills only those); the rest were added
// 2026-12-06 and are neutral at their defaults: hall type, no early reflections, 1x bass decay, no freeze, no ducking.
enum ReverbParameter { rvPredelay, rvSize, rvDecay, rvDamping, rvLowCut, rvHighCut, rvModulation, rvWidth, rvMix,
    rvType, rvEarly, rvDiffusion, rvBass, rvCrossover, rvFreeze, rvDuck };
enum DelayParameter { dlTime, dlSync, dlDivision, dlFeedback, dlPingPong, dlLowCut, dlHighCut, dlModDepth, dlModRate,
    dlDuck, dlWidth, dlMix };
enum ModulationParameter { mdMode, mdRate, mdDepth, mdDelay, mdFeedback, mdStages, mdVoices, mdSpread, mdMix };
enum UtilityParameter { utGain, utPan, utInvertLeft, utInvertRight, utChannels, utDcBlock };
// Dynamic EQ: four bands of eight parameters, then shared attack, release and output.
enum DynamicEqBandParameter { deqEnabled, deqType, deqFrequency, deqQ, deqGain, deqThreshold, deqRatio, deqRange,
    deqBandParameterCount };
inline constexpr int deqBands = 4;
enum DynamicEqParameter { deqAttack = deqBands * deqBandParameterCount, deqRelease, deqOutput };
enum ConvolutionParameter { cvSource, cvLength, cvReverse, cvPredelay, cvLowCut, cvHighCut, cvWidth, cvGain, cvMix };
enum AmpParameter { ampModel, ampGain, ampBass, ampMid, ampTreble, ampPresence, ampCabinet, ampOutput, ampMix };
enum TapeParameter { tpMode, tpDrive, tpSpeed, tpWow, tpFlutter, tpNoise, tpCrackle, tpWear, tpSeed, tpOutput, tpMix };
enum AutoFilterParameter { afType, afCutoff, afResonance, afDrive, afRate, afSync, afDivision, afShape, afDepth, afSpread,
    afEnvelope, afAttack, afRelease, afMix };
enum TremoloParameter { trmMode, trmRate, trmSync, trmDivision, trmDepth, trmShape, trmSpread };
enum LofiParameter { lfBits, lfRate, lfAntiAlias, lfDrive, lfOutput, lfMix };
// Delay note divisions (in quarter notes), matching the "division" choice list.
inline constexpr float delayDivisions[]{.125f, 1.f / 6, .25f, .375f, 1.f / 3, .5f, .75f, 2.f / 3, 1, 1.5f, 2, 4};
inline constexpr int parameterLimit = firstBand + 4 * bandParameterCount;
using Values = std::array<float, parameterLimit>;

std::span<const ParameterSpec> parameterSpecs(DynamicsKind);
Values defaultValues(DynamicsKind);
const char* typeName(DynamicsKind);
const char* displayName(DynamicsKind);

class StereoDelay {
public:
    void prepare(int maximumDelay);
    void reset() noexcept;
    void push(float left, float right) noexcept;
    float read(int channel, int delay) const noexcept;
    int index(int delay) const noexcept;
    int capacity() const noexcept { return audio.getNumSamples(); }
    void advance() noexcept;
private:
    juce::AudioBuffer<float> audio;
    int position = 0;
};

// A changing delay tap fades for 5 ms; the PDC graph still changes
// asynchronously, but the processor does not introduce a hard waveform step.
struct DelayTransition {
    int current = -1, previous = 0, remaining = 0, length = 1;
    void configure(int delay, double rate) noexcept;
    float read(const StereoDelay&, int channel) const noexcept;
    void advance() noexcept { if (remaining) --remaining; }
};

// Actual 4x interpolated peaks from BS.1770-4 Annex 2's four polyphase FIRs.
class TruePeakDetector {
public:
    void reset() noexcept;
    struct Result { float peak = 0; };
    Result process(int channel, float sample) noexcept;
private:
    std::array<std::array<float, 12>, 2> history{};
    std::array<int, 2> position{};
};

class LimiterDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    int latency(const Values&) const noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    StereoDelay delay;
    juce::AudioBuffer<float> bounds;
    TruePeakDetector detector;
    DelayTransition tap;
    std::array<float, 2> envelope{1, 1};
};

class GateDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    int latency(const Values&) const noexcept;
    void process(juce::AudioBuffer<float>&, const juce::AudioBuffer<float>& sidechain,
                 int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    StereoDelay delay, detectorDelay;
    DelayTransition tap;
    juce::dsp::StateVariableTPTFilter<float> high, low;
    float openness = 0;
    int holdRemaining = 0;
    bool opened = false;
};

class SaturatorDSP {
public:
    SaturatorDSP();
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    int latency(const Values&) const noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    static float transfer(int shape, float sample) noexcept;
    static double antiderivative(int shape, double sample) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    juce::dsp::Oversampling<float> twice, fourTimes;
    StereoDelay dryDelay;
    juce::AudioBuffer<float> input, alternate;
    struct AntialiasState {
        std::array<double, 2> previous{};
        std::array<bool, 2> primed{};
        std::array<std::array<float, 4>, 2> padding{};
        void reset() noexcept { *this = {}; }
    };
    std::array<AntialiasState, 2> antialias;
    void render(juce::AudioBuffer<float>&, int frames, int mode, const Values&) noexcept;
    double inputEnergy = 0, outputEnergy = 0;
    float compensation = 1;
    int previousMode = -1, transitionMode = -1, transitionRemaining = 0;
};

class MultibandDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    int latency(const Values&) const noexcept { return 0; }
    void process(juce::AudioBuffer<float>&, const juce::AudioBuffer<float>& sidechain,
                 int frames, const Values&) noexcept;
    std::array<float, 4> reduction{}, upward{};
private:
    struct Crossover {
        std::array<juce::dsp::LinkwitzRileyFilter<float>, 3> split;
        std::array<std::array<juce::dsp::LinkwitzRileyFilter<float>, 3>, 3> phase;
        void prepare(const juce::dsp::ProcessSpec&);
        void reset() noexcept;
        void configure(int bands, const std::array<float, 3>&);
        std::array<float, 4> process(int channel, float sample, int bands) noexcept;
    } programme, detector;
    double rate = 48000;
    std::array<float, 4> gainDb{};
};

// Feed-forward log-domain compressor (Giannoulis, Massberg & Reiss, JAES 2012):
// soft-knee gain computer, then a branching smoothed gain in dB. Auto release
// adds a slow-charging envelope so sustained reduction releases slowly while
// isolated transients still release at the fast time.
class CompressorDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, const juce::AudioBuffer<float>& sidechain, int frames, const Values&) noexcept;
    static float staticGainDb(float levelDb, float threshold, float ratio, float knee) noexcept;
    static float autoMakeupDb(const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    juce::dsp::StateVariableTPTFilter<float> highpass;
    std::array<float, 2> power{}, fast{}, slow{};
};

// Split-band de-esser: a 4th-order Linkwitz-Riley crossover feeds a fast peak
// detector on the high band; only the high band is turned down (or the whole
// signal in wideband mode). Reduction = level above threshold, capped at range.
class DeesserDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, const juce::AudioBuffer<float>& sidechain, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    juce::dsp::LinkwitzRileyFilter<float> programme, detector;
    float envelope = 0;
};

// Level-independent transient shaper: two envelope pairs on a 3 ms power
// envelope. Fast-minus-slow attack (dB) marks onsets, slow-minus-fast release
// marks tails; the gain is a percentage of each difference, clamped to ±15 dB.
class TransientDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{}, upward{};
private:
    double rate = 48000;
    float power = 0, attackFast = 0, attackSlow = 0, releaseFast = 0, releaseSlow = 0;
};

// Mid/side width with optional mono bass: side below the crossover is removed;
// mid goes through the matching Linkwitz-Riley allpass so the bands stay in phase.
class ImagerDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    float correlation = 1;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    juce::dsp::LinkwitzRileyFilter<float> side, mid;
    double sumLR = 0, sumLL = 0, sumRR = 0;
};

// Eight-line feedback delay network (Jot & Chaigne 1991) with a Hadamard
// feedback matrix, per-line one-pole absorption filters set from the low- and
// high-frequency decay times, Catmull-Rom-interpolated slow delay modulation, input allpass diffusion
// and pre-delay. Lossless matrix + |filter| < 1 keeps it stable at any setting.
// Added 2026-12-06: room type (line scale, early-reflection pattern, input density), a tapped early-reflection
// line, adjustable input diffusion, a first-order low shelf per line for a separate bass decay (|shelf x absorption|
// stays below the bass gain, so still stable), freeze (lines go near-lossless at RT60 60 s, input muted) and
// ducking of the wet signal by the dry level.
class ReverbDSP {
public:
    static constexpr int lines = 8;
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    /** `extended` reads the parameters after rvMix; without it they take their neutral defaults, so callers that
     *  fill only the classic nine values (the synth's FX reverb) sound exactly as before. */
    void process(juce::AudioBuffer<float>&, int frames, const Values&, bool extended = false) noexcept;
    /** reduction[0]: deepest ducking in the last block, dB. */
    std::array<float, 4> reduction{};
    /** Line-scale factor of each room type (hall, room, chamber, plate). */
    static float typeScale(int type) noexcept;
private:
    struct Line {
        std::vector<float> buffer;
        int write = 0;
        float length = 0, filterState = 0, lowState = 0;
        double phase = 0;
    };
    struct Allpass {
        std::vector<float> buffer;
        int position = 0;
        float process(float x, float g) noexcept;
    };
    double rate = 48000;
    std::array<Line, lines> network;
    std::array<std::array<Allpass, 4>, 2> diffusers;
    StereoDelay predelay, early;
    juce::dsp::StateVariableTPTFilter<float> lowCut, highCut;
    float smoothedSize = -1, freezeAmount = -1, duckEnvelope = 0;
};

// Stereo or ping-pong delay with tempo sync, filtered feedback, Catmull-Rom
// interpolated modulation, input ducking and M/S width on the echoes.
class DelayDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&, double bpm) noexcept;
    static float delayMs(const Values&, double bpm) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    std::array<std::vector<float>, 2> lines;
    int write = 0;
    float smoothedSamples = -1, duckEnvelope = 0;
    double phase = 0;
    juce::dsp::StateVariableTPTFilter<float> lowCut, highCut;
};

// Chorus (1-4 voices), flanger (with feedback) or phaser (2-12 TPT allpass
// stages with feedback), all from one sine LFO with a stereo phase spread.
class ModulationDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    std::array<std::vector<float>, 2> lines;
    int write = 0;
    double phase = 0;
    std::array<float, 2> feedback{};
    std::array<std::array<float, 12>, 2> allpass{};
};

// Gain, balance, polarity, channel routing and DC blocking: the controls an
// experiment needs to hold every other variable fixed.
class UtilityDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    std::array<float, 2> dcInput{}, dcOutput{};
};

// Four-band dynamic EQ. Each band is a Simper trapezoidal SVF (bell or shelf)
// whose gain = static gain + dynamic gain; the dynamic part follows the level
// of the same band in the key signal: (level - threshold)(1 - 1/ratio), clamped
// to range (negative range cuts when loud, positive boosts when loud).
class DynamicEqDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, const juce::AudioBuffer<float>& sidechain, int frames, const Values&) noexcept;
    static float dynamicGainDb(float levelDb, float threshold, float ratio, float range) noexcept;
    std::array<float, 4> reduction{}, upward{};
private:
    struct Svf { float ic1 = 0, ic2 = 0; };
    double rate = 48000;
    std::array<std::array<Svf, 2>, deqBands> programme{}, detector{};
    std::array<float, deqBands> envelope{};
};

/** Transposed direct form II biquad with RBJ cookbook designs; coefficients are recomputed in place (no allocation). */
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    std::array<float, 2> s1{}, s2{};
    void reset() noexcept { s1 = {}; s2 = {}; }
    float process(int channel, float x) noexcept {
        const auto y = b0 * x + s1[(size_t)channel];
        s1[(size_t)channel] = b1 * x - a1 * y + s2[(size_t)channel];
        s2[(size_t)channel] = b2 * x - a2 * y;
        return y;
    }
    enum Type { lowPass, highPass, peak, lowShelf, highShelf };
    void design(Type, double sampleRate, double frequency, double q, double gainDb = 0) noexcept;
};

// Guitar amp: input gain into a 2x oversampled preamp (one stage clean, two
// asymmetric stages crunch, three high gain), passive-style tone stack, power
// amp soft clip, presence, then one of three speaker-cabinet filter models.
class AmpDSP {
public:
    AmpDSP();
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    int latency() const noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    juce::dsp::Oversampling<float> oversampling;
    juce::AudioBuffer<float> dry;
    StereoDelay dryDelay;
    Biquad tight, interstage, fizz, bass, mid, treble, presence;
    std::array<Biquad, 4> cabinet;
};

// Tape or vinyl character: tape saturation with head bump and speed-dependent
// high-frequency loss, wow and flutter (modulated delay), hiss; or vinyl wear
// band-limiting, rumble, surface noise and crackle. Noise is seeded, so a
// render is identical every time for the same seed.
class TapeDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    int latency() const noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000;
    std::array<std::vector<float>, 2> lines;
    int write = 0;
    double wowPhase = 0, flutterPhase = 0;
    uint32_t noiseState = 1, seededWith = 0xffffffffu;
    float rumble = 0, crackle = 0, crackleHighpass = 0, crackleInput = 0;
    StereoDelay dryDelay;
    Biquad headBump, rolloff, rolloff2, wearLow, wearHigh, hiss;
};

/** Shared LFO: sine, triangle, (softened) square or seeded sample-and-hold, value in [-1, 1]. */
float lfoValue(int shape, double phase, uint32_t cycleSeed) noexcept;

// Auto filter: Simper SVF (low/high/band-pass or notch) with drive; the cutoff
// moves by LFO depth (octaves, free or tempo-synced) plus an envelope follower
// (octaves at 0 dBFS input, nothing below -60 dBFS).
class AutoFilterDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&, double bpm) noexcept;
    std::array<float, 4> reduction{}, upward{};   // upward[0]: current cutoff in octaves above the set cutoff
private:
    double rate = 48000, phase = 0;
    std::array<float, 2> ic1{}, ic2{};
    float envelope = 0;
};

// Tremolo (gain dips by depth) or auto-pan (cosine balance), free or tempo-synced LFO.
class TremoloDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&, double bpm) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000, phase = 0;
};

// Bit-depth reduction and sample-and-hold rate reduction, with optional
// anti-alias low-pass at the target Nyquist and soft drive.
class LofiDSP {
public:
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    double rate = 48000, holdPhase = 1;
    std::array<float, 2> held{};
    Biquad antiAlias, antiAlias2;
};

// One impulse response prepared for uniformly partitioned convolution: the
// FFT of every 256-sample partition, plus a coarse envelope for the display.
struct ImpulseKernel {
    static constexpr int partition = 256;
    int partitions = 0;
    std::array<std::vector<float>, 2> spectra;   // per channel: partitions x (partition + 1) complex, interleaved
    std::vector<float> envelopeDb;              // 200 points, peak level per slice, dB re the loudest slice
    double seconds = 0;
    juce::String signature;
};

// Uniformly partitioned overlap-save convolution (256-sample partitions, 256
// samples of reported latency, dry path delayed to match). Kernels are built
// off the audio thread and handed over through an atomic slot, so loading or
// switching an impulse response never allocates on the audio thread.
class ConvolutionDSP {
public:
    static constexpr int partition = ImpulseKernel::partition;
    static constexpr double maximumSeconds = 8;
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    /** The built-in rooms (source 1..4): seeded, so every build is identical. */
    static juce::AudioBuffer<float> syntheticImpulse(int source, double sampleRate);
    static juce::String signature(const Values&, int fileGeneration, double sampleRate);
    /** Builds from a file (source 0) or a built-in room; resamples, trims, reverses and normalises to unit energy. */
    static std::unique_ptr<ImpulseKernel> build(const Values&, const juce::AudioBuffer<float>* file, double fileRate,
                                                double sampleRate, const juce::String& signature);
    void offer(std::unique_ptr<ImpulseKernel>) noexcept;     // any thread; picked up at the next block
    std::unique_ptr<ImpulseKernel> takeRetired() noexcept;   // message thread frees replaced kernels
    const ImpulseKernel* active() const noexcept { return current.get(); }
    juce::String pendingOrActiveSignature() const noexcept;
    double sampleRate() const noexcept { return rate; }
    // The offline fixture builds built-in rooms synchronously; the host builds on the message thread.
    bool offlineBuilds = true;
    std::array<float, 4> reduction{};
private:
    void runPartition(int channel) noexcept;
    double rate = 48000;
    std::unique_ptr<ImpulseKernel> current;
    std::atomic<ImpulseKernel*> incoming{nullptr}, retired{nullptr};
    juce::dsp::FFT fft{9};                                   // 512 = 2 x partition
    std::array<std::vector<float>, 2> history, output, fdl;  // fdl: maximum partitions x (partition + 1) complex
    std::vector<float> scratch;
    int fill = 0, fdlPosition = 0, maximumPartitions = 0;
    StereoDelay predelay, dryDelay;
    juce::dsp::StateVariableTPTFilter<float> lowCut, highCut;
};

// The native host and offline test fixture use this exact processor.
class DynamicsDSP {
public:
    explicit DynamicsDSP(DynamicsKind type) : kind(type) {}
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    int latency(const Values&) const noexcept;
    void process(juce::AudioBuffer<float>&, const juce::AudioBuffer<float>& sidechain,
                 int frames, const Values&) noexcept;
    std::array<float, 4> gainReduction() const noexcept;
    std::array<float, 4> upwardGain() const noexcept {
        return kind == DynamicsKind::transient ? transient.upward
            : kind == DynamicsKind::dynamicEq ? dynamicEq.upward
            : kind == DynamicsKind::autoFilter ? autoFilter.upward : multiband.upward;
    }
    float correlation() const noexcept { return imager.correlation; }
    ConvolutionDSP& convolver() noexcept { return convolution; }
    /** Tempo for synced devices (delay); the host sets it from the tempo map every block. */
    void setTempo(double bpm) noexcept { tempo = bpm > 0 ? bpm : 120; }
private:
    DynamicsKind kind;
    LimiterDSP limiter;
    GateDSP gate;
    SaturatorDSP saturator;
    MultibandDSP multiband;
    CompressorDSP compressor;
    DeesserDSP deesser;
    TransientDSP transient;
    ImagerDSP imager;
    ReverbDSP reverb;
    DelayDSP delay;
    ModulationDSP modulation;
    UtilityDSP utility;
    DynamicEqDSP dynamicEq;
    ConvolutionDSP convolution;
    AmpDSP amp;
    TapeDSP tape;
    AutoFilterDSP autoFilter;
    TremoloDSP tremolo;
    LofiDSP lofi;
    double tempo = 120;
};
}
