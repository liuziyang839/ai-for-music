#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <span>
#include <vector>

namespace afm::builtin {
enum class DynamicsKind { limiter, gate, saturator, multiband, compressor, deesser, transient, imager, reverb };
inline constexpr DynamicsKind allDynamicsKinds[]{DynamicsKind::limiter, DynamicsKind::gate, DynamicsKind::saturator,
    DynamicsKind::multiband, DynamicsKind::compressor, DynamicsKind::deesser, DynamicsKind::transient,
    DynamicsKind::imager, DynamicsKind::reverb};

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
enum ReverbParameter { rvPredelay, rvSize, rvDecay, rvDamping, rvLowCut, rvHighCut, rvModulation, rvWidth, rvMix };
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
class ReverbDSP {
public:
    static constexpr int lines = 8;
    void prepare(double sampleRate, int blockSize);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const Values&) noexcept;
    std::array<float, 4> reduction{};
private:
    struct Line {
        std::vector<float> buffer;
        int write = 0;
        float length = 0, filterState = 0;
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
    StereoDelay predelay;
    juce::dsp::StateVariableTPTFilter<float> lowCut, highCut;
    float smoothedSize = -1;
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
        return kind == DynamicsKind::transient ? transient.upward : multiband.upward;
    }
    float correlation() const noexcept { return imager.correlation; }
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
};
}
