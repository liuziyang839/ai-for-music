#pragma once
#include "BuiltinDynamicsDSP.h"
#include <atomic>
#include <memory>
#include <vector>

namespace afm::builtin {
enum class AnalysisKind { equaliser, loudness, spectrum };
enum EqParameter { eqEnabled, eqType, eqFrequency, eqGain, eqQ, eqSlope, eqChannel, eqSolo, eqBandParameters };
inline constexpr int eqBands = 8;
inline constexpr int analysisFirst = eqBands * eqBandParameters;
enum AnalysisParameter { fftSize = analysisFirst, averageMs, spectrumSlope, spectrumChannel, spectrumFreeze,
                         spectrumSource, spectrumPeakHold, eqPhase, eqOutput, analysisParameterCount };
using AnalysisValues = std::array<float, analysisParameterCount>;
std::span<const ParameterSpec> analysisParameterSpecs(AnalysisKind);
AnalysisValues analysisDefaultValues(AnalysisKind);
const char* analysisTypeName(AnalysisKind);
const char* analysisDisplayName(AnalysisKind);
juce::var equaliserResponse(const AnalysisValues&, double sampleRate);

class EqualiserDSP {
public:
    EqualiserDSP();
    void prepare(double sampleRate);
    void reset() noexcept;
    void process(juce::AudioBuffer<float>&, int frames, const AnalysisValues&) noexcept;
private:
    struct Band {
        std::array<std::array<juce::dsp::IIR::Filter<double>, 2>, 8> sections;
        std::array<float, eqBandParameters> previous{};
        int count = 0, channel = 0;
        bool enabled = false;
    };
    void configure(Band&, const float* settings, bool soloing) noexcept;
    std::array<Band, eqBands> bands;
    double rate = 48000;
    bool configured = false, previousSolo = false;
};

// Linear-phase mode of the spectral equaliser: the same eight-band magnitude response as a symmetric FIR
// (frequency sampling, Blackman window), run by uniformly partitioned overlap-save convolution. Latency is
// half the FIR plus one partition. Bands on Mid / Side run in the M/S domain; when Mid/Side and left-only /
// right-only bands are mixed, the left-only / right-only bands are left out (reported as ignoredBands).
struct LinearPhaseKernel {
    int partitions = 0;
    bool midSide = false;
    int ignoredBands = 0;
    std::array<std::vector<float>, 2> spectra;   // per side: partitions x (partition + 1) complex, interleaved
};
class LinearPhaseEQ {
public:
    static constexpr int partition = 256;
    static int firLength(double sampleRate) noexcept { return sampleRate <= 50000 ? 4096 : sampleRate <= 100000 ? 8192 : 16384; }
    static int latencySamples(double sampleRate) noexcept { return firLength(sampleRate) / 2 + partition; }
    static std::unique_ptr<LinearPhaseKernel> build(const AnalysisValues&, double sampleRate);
    void prepare(double sampleRate);
    void reset() noexcept;
    void offer(std::unique_ptr<LinearPhaseKernel>) noexcept;     // any thread; taken at the next partition
    std::unique_ptr<LinearPhaseKernel> takeRetired() noexcept;   // message thread frees replaced kernels
    bool ready() const noexcept { return current != nullptr || incoming.load() != nullptr; }
    void process(juce::AudioBuffer<float>&, int frames) noexcept;
private:
    void convolve(const LinearPhaseKernel&, std::array<std::vector<float>, 2>& out) noexcept;
    double rate = 48000;
    std::unique_ptr<LinearPhaseKernel> current;
    std::atomic<LinearPhaseKernel*> incoming{nullptr}, retired{nullptr};
    juce::dsp::FFT fft{9};
    std::array<std::vector<float>, 2> history, fdl, output, fading;
    std::vector<float> scratch, mixed;
    int fill = 0, fdlPosition = 0, maximumPartitions = 16;
    bool crossfade = false;
};

// Long-term average input power spectrum, collected while a match EQ is learning.
struct LearnedSpectrum {
    double sampleRate = 48000, seconds = 0;
    int fftSize = 0;
    std::vector<double> power;   // fftSize / 2 + 1 bins, mean power of both input channels
};

struct AnalysisSettings {
    int sizeIndex = 2, source = 2;
    float averagingMs = 500, slope = 4.5f;
    bool midSide = false, frozen = false, peakHold = true;
    bool operator==(const AnalysisSettings&) const = default;
};
struct LoudnessReading {
    double seconds = 0, momentary = -120, shortTerm = -120, integrated = -120, range = 0;
    double truePeak = -120, maximumMomentary = -120, maximumShortTerm = -120;
    // Unweighted 300 ms window: phase correlation (-1..+1, 0 when silent) and sine-calibrated RMS (AES17) for K-System meters.
    double correlation = 0, rmsLeft = -120, rmsRight = -120;
};

// One audio producer and one message-thread consumer. FFTs, gating statistics,
// histories and JSON allocation all run on the consumer.
class AnalysisPipeline {
public:
    explicit AnalysisPipeline(bool measureLoudness);
    ~AnalysisPipeline();
    void prepare(double sampleRate);
    void requestReset();
    void configure(const AnalysisSettings&);
    void setSpectrumActive(bool);
    void setRunning(bool) noexcept;
    void process(const float* beforeLeft, const float* beforeRight, const float* afterLeft,
                 const float* afterRight, int frames) noexcept;
    void drain();
    juce::var statistics() const;
    const LoudnessReading& loudness() const;
    void setLearning(bool);                    // message thread; starting clears what was learned
    bool learning() const;
    LearnedSpectrum learned() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
