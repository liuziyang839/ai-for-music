// Live output tap for the built-in instruments' window oscilloscopes (multisample, drum synth, electric piano, organ):
// the audio thread pushes the newest mono output into a lock-free ring; statistics() turns the latest 2048 samples
// into a steady two-cycle view with the synth's scope helper (synth::scopeTrace: pitch by normalised autocorrelation,
// view from the steepest rising zero crossing), so every instrument's scope behaves like the synth's.
#pragma once

#include "SynthDSP.h"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include <juce_core/juce_core.h>

namespace afm {
class InstrumentScope {
public:
    /** Audio thread: the block just rendered (right may be null for mono). */
    void push(const float* left, const float* right, int count) noexcept {
        auto written = writtenSamples.load(std::memory_order_relaxed);
        for (int i = 0; i < count; ++i, ++written)
            ring[written & (size - 1)].store(right ? .5f * (left[i] + right[i]) : left[i], std::memory_order_relaxed);
        writtenSamples.store(written, std::memory_order_release);
    }
    /** Message thread: adds "scope" (192 points, 3 decimals, empty when silent) and "scopeHz" (0 = no clear pitch). */
    void addTo(juce::DynamicObject& row, double sampleRate) const {
        std::vector<float> recent(span);
        const auto end = writtenSamples.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < (uint32_t)span; ++i)
            recent[i] = ring[(end - (uint32_t)span + i) & (size - 1)].load(std::memory_order_relaxed);
        const auto trace = synth::scopeTrace(recent.data(), span, sampleRate, 192);
        juce::Array<juce::var> values;
        // Rounded in double: a rounded float widened to double prints as 0.123000003..., which bloats every push.
        for (const auto value : trace.values) values.add(std::round((double)value * 1000.0) / 1000.0);
        row.setProperty("scope", values);
        row.setProperty("scopeHz", std::round((double)trace.hz * 10.0) / 10.0);
    }
private:
    static constexpr uint32_t size = 4096;   // power of two: the write index wraps with a mask
    static constexpr int span = 2048;
    std::array<std::atomic<float>, size> ring{};
    std::atomic<uint32_t> writtenSamples{0};
};
}
