#include "../src/BuiltinDynamicsDSP.h"
#include <iostream>
#include <stdexcept>

using namespace juce;
using namespace afm::builtin;
namespace {
void check(bool valid, const String& message) { if (!valid) throw std::runtime_error(message.toStdString()); }
DynamicsKind kindFor(const String& type) {
    for (const auto kind : {DynamicsKind::limiter, DynamicsKind::gate, DynamicsKind::saturator, DynamicsKind::multiband})
        if (type == typeName(kind)) return kind;
    throw std::runtime_error("Unknown processor type");
}
var run(const var& request) {
    const auto kind = kindFor(request["type"].toString());
    auto values = defaultValues(kind);
    const auto specs = parameterSpecs(kind);
    if (auto* parameters = request["parameters"].getDynamicObject())
        for (const auto& item : parameters->getProperties()) {
            bool found = false;
            for (size_t i = 0; i < specs.size(); ++i) if (item.name.toString() == specs[i].id) {
                const auto value = (float)item.value;
                check(std::isfinite(value) && value >= specs[i].minimum && value <= specs[i].maximum, "Parameter out of range");
                values[i] = value; found = true;
            }
            check(found, "Unknown parameter " + item.name.toString());
        }
    const double rate = request.getProperty("sampleRate", 48000.0);
    const int blockSize = request.getProperty("blockSize", 128);
    check(rate >= 8000 && rate <= 192000 && blockSize > 0 && blockSize <= 8192, "Invalid processing configuration");
    const File source(request["input"].toString()), destination(request["output"].toString());
    MemoryBlock bytes;
    check(source.loadFileAsData(bytes) && bytes.getSize() > 0 && bytes.getSize() % (4 * sizeof(float)) == 0, "Expected interleaved four-channel float32 input");
    const auto frames = (int)(bytes.getSize() / (4 * sizeof(float)));
    const auto* input = static_cast<const float*>(bytes.getData());
    AudioBuffer<float> programme(2, blockSize), key(2, blockSize);
    std::vector<float> rendered((size_t)frames * 2);
    std::vector<double> timings;
    timings.reserve((size_t)(frames / blockSize + 1));
    DynamicsDSP processor(kind);
    processor.prepare(rate, blockSize);
    const auto ticksPerSecond = Time::getHighResolutionTicksPerSecond();
    std::array<float, 4> reduction{}, upward{};
    for (int offset = 0; offset < frames; offset += blockSize) {
        const int count = std::min(blockSize, frames - offset);
        for (int i = 0; i < count; ++i) for (int c = 0; c < 2; ++c) {
            programme.setSample(c, i, input[(offset + i) * 4 + c]);
            key.setSample(c, i, input[(offset + i) * 4 + c + 2]);
        }
        const auto begin = Time::getHighResolutionTicks();
        processor.process(programme, key, count, values);
        const auto elapsed = Time::getHighResolutionTicks() - begin;
        if (offset >= blockSize * 20 && count == blockSize) timings.push_back(elapsed * 1.e6 / ticksPerSecond);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < count; ++i)
            rendered[(size_t)(offset + i) * 2 + (size_t)c] = programme.getSample(c, i);
        const auto currentReduction = processor.gainReduction(), currentUpward = processor.upwardGain();
        for (size_t b = 0; b < 4; ++b) {
            reduction[b] = std::max(reduction[b], currentReduction[b]);
            upward[b] = std::max(upward[b], currentUpward[b]);
        }
    }
    check(destination.replaceWithData(rendered.data(), rendered.size() * sizeof(float)), "Could not write rendered samples");
    std::sort(timings.begin(), timings.end());
    auto* result = new DynamicObject();
    result->setProperty("latencySamples", processor.latency(values));
    result->setProperty("sampleRate", rate); result->setProperty("blockSize", blockSize);
    result->setProperty("frames", frames); result->setProperty("measuredBlocks", (int)timings.size());
    if (!timings.empty()) {
        result->setProperty("medianMicros", timings[timings.size() / 2]);
        result->setProperty("p95Micros", timings[(timings.size() - 1) * 95 / 100]);
        result->setProperty("maximumMicros", timings.back());
    }
    Array<var> reductions, boosts;
    for (size_t b = 0; b < 4; ++b) { reductions.add(reduction[b]); boosts.add(upward[b]); }
    result->setProperty("gainReductionDb", reductions); result->setProperty("upwardGainDb", boosts);
    return var(result);
}
}
int main(int argc, char** argv) {
    try {
        check(argc == 2, "Usage: AFMBuiltinDSPTest request.json");
        const File file = File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[1]));
        const auto request = JSON::parse(file);
        check(request.isObject(), "Invalid JSON request");
        std::cout << JSON::toString(run(request), true).toStdString() << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
