#pragma once

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <span>

namespace afm::pitchTune {

enum Parameter {
    scaleSource, root, scale, chordScale, retuneMs, humanize, flexCents, vibrato, transpose,
    detune, a4, formant, formantShift, range, rangeMinHz, rangeMaxHz, latencyMode, mix,
    customFirst, bypassFirst = customFirst + 12, parameterCount = bypassFirst + 12
};

struct Spec {
    const char* id;
    const char* name;
    float minimum, maximum, initial, step;
    const char* unit = "";
    const char* choices = "";
};
using Values = std::array<float, parameterCount>;
std::span<const Spec, parameterCount> specs() noexcept;
Values defaults() noexcept;
int latencySamples(double rate, bool quality) noexcept;
int scaleIndex(const char* name) noexcept;
uint16_t scaleMask(int root, int scale) noexcept;

struct Targets {
    uint16_t key = 0, chord = 0;
    std::bitset<128> midi;
};

struct Point {
    uint64_t sequence = 0;
    double seconds = 0;
    float inputMidi = -1, confidence = 0, targetMidi = -1, correctionCents = 0;
    uint16_t notes = 0;
};

class History {
public:
    static constexpr int capacity = 400;
    void publish(const Point&) noexcept;
    uint64_t latest() const noexcept { return sequence.load(); }
    bool read(uint64_t, Point&) const noexcept;

private:
    struct Slot {
        std::atomic<uint64_t> tag{0};
        std::atomic<double> seconds{0};
        std::atomic<float> input{-1}, confidence{0}, target{-1}, correction{0};
        std::atomic<uint16_t> notes{0};
    };
    std::array<Slot, capacity> slots;
    std::atomic<uint64_t> sequence{0};
};

class DSP {
public:
    void prepare(double sampleRate) noexcept;
    void reset(int64_t timelineSample = 0) noexcept;
    void process(float* left, float* right, int count, const Values&, const Targets&,
                 double editSeconds, bool processWet = true) noexcept;
    const History& history() const noexcept { return telemetry; }

private:
    static constexpr int ringSize = 32768, analysisSize = 1024, lpcOrder = 32;
    using Ring = std::array<float, ringSize>;
    using Coefficients = std::array<float, lpcOrder>;
    using FilterState = std::array<float, lpcOrder>;
    struct SlopeGuard {
        struct Entry { int64_t sample; float delta; };
        static constexpr int slots = 512;
        std::array<Entry, slots> peaks;
        int first = 0, end = 0;
        float previousDry = 0, previousOutput = 0;
        float process(float dry, float proposed, int64_t sample, int window) noexcept;
        void reset() noexcept;
    };
    struct LevelFollower {
        float dryPower = 0, wetPower = 0;
        float match(float dry, float wet, float step) noexcept;
    };
    std::array<Ring, 2> input{}, residual{};
    std::array<FilterState, 2> synthesis{};
    std::array<SlopeGuard, 2> slopes;
    std::array<LevelFollower, 2> levels{};
    std::array<float, analysisSize * 2> analysis{};
    std::array<float, analysisSize / 2> difference{};
    Coefficients inverse{}, envelope{};
    History telemetry;
    int64_t cursor = 0;
    int analysisAt = 0, analysisCount = 0, decimation = 4, decimationCount = 0;
    int detectionHop = 240, telemetryHop = 480, detectIn = 0, publishIn = 0, slopeWindow = 48;
    int held = 0, note = -1, pendingNote = -1, pendingFrames = 0, voicedFrames = 0, missedFrames = 0;
    int harmonicHold = 0;
    double rate = 48000, analysisRate = 12000;
    float previousInput = 0, lowpass = 0, lowpass2 = 0, filtered = 0, lowpassStep = .3f;
    float hz = 0, inputMidi = -1, certainty = 0, centre = -1, correction = 0, phase = 0;
    float hzForShift = 0, deltaHz = 0, deltaTarget = 0, wetGain = 0, sourcePhase = 0, grainMix = 0;
    float envelopeGain = 1;
    uint16_t activeNotes = 0;
    float targetMidi = -1;

    float sample(const Ring&, int64_t at) const noexcept;
    float interpolate(const Ring&, int delay, float offset) const noexcept;
    void pushAnalysis(float) noexcept;
    void detect(const Values&) noexcept;
    void fitEnvelope(float formantSemitones, int delay) noexcept;
    void selectTarget(const Values&, const Targets&) noexcept;
};

} // namespace afm::pitchTune
