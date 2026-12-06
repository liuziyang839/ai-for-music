#pragma once
#include "BuiltinDynamicsDSP.h"
#include <utility>
#include <vector>

namespace afm::builtin {
inline constexpr int samplerPads = 32, samplerVoices = 64;
enum SamplerGlobal { samplerPolyphony, samplerMono, samplerGlide, samplerGlobalCount };
enum SamplerParameter {
    sampleMode, sampleRoot, sampleKeyTrack, sampleTune, sampleStart, sampleEnd,
    sampleLoop, sampleLoopStart, sampleLoopEnd, sampleCrossfade,
    sampleAttack, sampleDecay, sampleSustain, sampleRelease,
    sampleFilter, sampleCutoff, sampleResonance, sampleFilterAttack, sampleFilterDecay,
    sampleFilterSustain, sampleFilterRelease, sampleFilterAmount, sampleVelocity,
    sampleGain, samplePan, sampleChoke, sampleMuted, sampleReverse, sampleFilterVelocity, sampleOutput, samplerParameterCount
};
using SamplerValues = std::array<float, samplerParameterCount>;
using SamplerControls = std::array<SamplerValues, samplerPads>;
using SamplerGlobals = std::array<float, samplerGlobalCount>;
std::span<const ParameterSpec> samplerGlobalSpecs();
std::span<const ParameterSpec> samplerPadSpecs(bool drums);
std::span<const ParameterSpec> samplerParameterSpecs(bool drums);
SamplerValues samplerDefaults(bool drums);

struct SampleView {
    const float* left = nullptr;
    const float* right = nullptr;
    int frames = 0;
    double rate = 48000;
};
struct DetectedRoot { int note = 60; double frequency = 0, confidence = 0; };
DetectedRoot detectSampleRoot(const juce::AudioBuffer<float>&, double rate);

// Sample storage and control snapshots belong to DrumRack. All voice/filter
// resources are prepared before processing. Rendering adds to existing buses.
class SamplerEngine {
public:
    void prepare(double sampleRate);
    void reset() noexcept;
    void noteOn(int slot, SampleView, int note, int channel, float velocity,
                const SamplerControls&, const SamplerGlobals&, int sourceNote = -1) noexcept;
    void noteOff(int note, int channel, const SamplerControls&) noexcept;
    void allNotesOff(int channel = 0) noexcept;
    void render(juce::AudioBuffer<float>&, int first, int count,
                const SamplerControls&, const SamplerGlobals&) noexcept;
    int activeVoices() const noexcept;
    std::array<float, 2> envelopeLevels(int slot) const noexcept;
    /** The sounding voices' read heads: (slot, position in the sample 0..1), at most `limit`, newest first. */
    std::vector<std::pair<int, float>> playheads(int limit) const;
    /** Sounding notes (the played key, its amplitude envelope level), loudest per key. */
    std::vector<std::pair<int, float>> sounding() const;
private:
    struct Voice {
        SampleView source;
        juce::ADSR amplitude, filterEnvelope;
        juce::dsp::StateVariableTPTFilter<float> filter;
        SamplerValues previous{};
        double frame = 0, readFrame = 0, pitch = 0, glideStep = 0;
        float velocity = 1;
        float amplitudeLevel = 0, filterLevel = 0;
        int slot = 0, note = 0, channel = 1, glideRemaining = 0, chokeRemaining = -1, filterTick = 0;
        uint64_t age = 0;
        bool active = false, configured = false, keyDown = false;
    };
    void configure(Voice&, const SamplerValues&) noexcept;
    std::array<Voice, samplerVoices> voices;
    double rate = 48000;
    uint64_t serial = 0;
};
}
