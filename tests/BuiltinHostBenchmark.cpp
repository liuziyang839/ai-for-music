#include "BuiltinHostBenchmark.h"
#include "../src/BuiltinDynamics.h"

namespace afm {
using namespace juce;
using namespace builtin;
var benchmarkBuiltinWrappers(Session& session) {
    constexpr double rate = 48000;
    constexpr int block = 128, blocks = 4000, warmup = 200;
    Array<var> results;
    for (const auto kind : {DynamicsKind::limiter, DynamicsKind::gate, DynamicsKind::saturator, DynamicsKind::multiband}) {
        for (int variant = 0; variant < 2; ++variant) {
            auto values = defaultValues(kind);
            if (variant) {
                if (kind == DynamicsKind::limiter) { values[truePeak] = 1; values[inputGain] = 20; }
                if (kind == DynamicsKind::gate) { values[gateLookahead] = 5; values[highpass] = 100; values[lowpass] = 8000; }
                if (kind == DynamicsKind::saturator) { values[oversampling] = 2; values[drive] = 24; }
                if (kind == DynamicsKind::multiband) { values[bandCount] = 4; values[firstBand + bandParameterCount + downRatio] = 8; }
            }
            auto plugin = session.edit->getPluginCache().createNewPlugin(typeName(kind), {});
            const auto specs = parameterSpecs(kind);
            for (size_t i = 0; i < specs.size(); ++i)
                plugin->getAutomatableParameterByID(specs[i].id)->setParameter(values[i], dontSendNotification);
            plugin->baseClassInitialise({te::TimePosition::fromSeconds(0), rate, block});
            DynamicsDSP reference(kind);
            reference.prepare(rate, block);
            AudioBuffer<float> audio(4, block), expected(2, block), key(2, block);
            std::vector<double> wrapperTimes, dspTimes;
            wrapperTimes.reserve(blocks); dspTimes.reserve(blocks);
            double maximumDelta = 0;
            const auto tickScale = 1.e6 / Time::getHighResolutionTicksPerSecond();
            for (int b = 0; b < blocks + warmup; ++b) {
                for (int i = 0; i < block; ++i) for (int c = 0; c < 2; ++c) {
                    const auto t = (b * block + i) / rate;
                    const auto value = (float)(.2 * std::sin(MathConstants<double>::twoPi * (997 + c * 300) * t)
                        + .04 * std::sin(MathConstants<double>::twoPi * 7919 * t));
                    audio.setSample(c, i, value); audio.setSample(c + 2, i, value);
                    expected.setSample(c, i, value); key.setSample(c, i, value);
                }
                const te::PluginRenderContext context(&audio, 0, block, nullptr, 0,
                    te::TimeRange(te::TimePosition::fromSeconds(b * block / rate),
                                  te::TimePosition::fromSeconds((b + 1) * block / rate)), true, false, false, false);
                auto started = Time::getHighResolutionTicks();
                plugin->applyToBufferWithAutomation(context);
                const auto wrapperMicros = (Time::getHighResolutionTicks() - started) * tickScale;
                started = Time::getHighResolutionTicks();
                reference.process(expected, key, block, values);
                const auto dspMicros = (Time::getHighResolutionTicks() - started) * tickScale;
                if (b >= warmup) { wrapperTimes.push_back(wrapperMicros); dspTimes.push_back(dspMicros); }
                for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i)
                    maximumDelta = std::max(maximumDelta, (double)std::abs(audio.getSample(c, i) - expected.getSample(c, i)));
            }
            plugin->baseClassDeinitialise();
            std::sort(wrapperTimes.begin(), wrapperTimes.end()); std::sort(dspTimes.begin(), dspTimes.end());
            results.add(object({{"type", typeName(kind)}, {"variant", variant}, {"blocks", blocks},
                {"wrapperMedianMicros", wrapperTimes[blocks / 2]}, {"wrapperP95Micros", wrapperTimes[blocks * 95 / 100]},
                {"wrapperMaximumMicros", wrapperTimes.back()}, {"dspMedianMicros", dspTimes[blocks / 2]},
                {"medianOverheadMicros", wrapperTimes[blocks / 2] - dspTimes[blocks / 2]}, {"maximumAudioDelta", maximumDelta}}));
        }
    }
    return object({{"sampleRate", rate}, {"blockSize", block}, {"results", results},
        {"scope", "te::Plugin::applyToBufferWithAutomation including parameter dispatch, scratch/sidechain copies, DSP and atomic telemetry; excludes graph scheduling"}});
}
}
