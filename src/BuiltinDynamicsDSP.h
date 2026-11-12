#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <span>

namespace afm::builtin {
enum class DynamicsKind { limiter, gate, saturator, multiband };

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
    std::array<float, 4> upwardGain() const noexcept { return multiband.upward; }
private:
    DynamicsKind kind;
    LimiterDSP limiter;
    GateDSP gate;
    SaturatorDSP saturator;
    MultibandDSP multiband;
};
}
