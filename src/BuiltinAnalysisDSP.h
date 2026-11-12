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
                         spectrumSource, spectrumPeakHold, analysisParameterCount };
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

struct AnalysisSettings {
    int sizeIndex = 2, source = 2;
    float averagingMs = 500, slope = 4.5f;
    bool midSide = false, frozen = false, peakHold = true;
    bool operator==(const AnalysisSettings&) const = default;
};
struct LoudnessReading {
    double seconds = 0, momentary = -120, shortTerm = -120, integrated = -120, range = 0;
    double truePeak = -120, maximumMomentary = -120, maximumShortTerm = -120;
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
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
