#include "../src/BuiltinDynamicsDSP.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include "../src/BuiltinAnalysisDSP.h"
#include <iostream>
#include <stdexcept>

using namespace juce;
using namespace afm::builtin;
juce::var runSamplerFixture(const juce::var&);
juce::var runSynthFixture(const juce::var&);
juce::var runMultisampleFixture(const juce::var&);
juce::var runDrumSynthFixture(const juce::var&);
juce::var runEPianoFixture(const juce::var&);
juce::var runOrganFixture(const juce::var&);
juce::var runPhysModFixture(const juce::var&);
juce::var runGranularFixture(const juce::var&);
namespace {
void check(bool valid, const String& message) { if (!valid) throw std::runtime_error(message.toStdString()); }
DynamicsKind kindFor(const String& type) {
    for (const auto kind : allDynamicsKinds)
        if (type == typeName(kind)) return kind;
    throw std::runtime_error("Unknown processor type");
}
var runDynamics(const var& request) {
    const auto kind = kindFor(request["type"].toString());
    auto values = defaultValues(kind);
    const auto specs = parameterSpecs(kind);
    const auto apply = [&](const var& parameterSet) {
        if (auto* parameters = parameterSet.getDynamicObject())
            for (const auto& item : parameters->getProperties()) {
                bool found = false;
                for (size_t i = 0; i < specs.size(); ++i) if (item.name.toString() == specs[i].id) {
                    const auto value = (float)item.value;
                    check(std::isfinite(value) && value >= specs[i].minimum && value <= specs[i].maximum, "Parameter out of range");
                    values[i] = value; found = true;
                }
                check(found, "Unknown parameter " + item.name.toString());
            }
    };
    apply(request["parameters"]);
    // Optional "changes": [{"frame": n, "parameters": {...}}], applied at the first block that starts at or after n.
    std::vector<std::pair<int, var>> changes;
    if (const auto* list = request["changes"].getArray())
        for (const auto& change : *list) changes.emplace_back((int)change["frame"], change["parameters"]);
    size_t nextChange = 0;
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
    if (kind == DynamicsKind::convolution && request.hasProperty("impulse")) {
        // An impulse response file for source 0 ("loaded file"), built exactly as the host builds it.
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader{formats.createReaderFor(File(request["impulse"].toString()))};
        check(reader != nullptr && reader->lengthInSamples > 0, "Could not read the impulse response file");
        const auto length = (int)std::min<int64>(reader->lengthInSamples, (int64)(ConvolutionDSP::maximumSeconds * reader->sampleRate));
        AudioBuffer<float> impulse((int)std::min(2u, reader->numChannels), length);
        reader->read(&impulse, 0, length, 0, true, true);
        auto& convolver = processor.convolver();
        convolver.offlineBuilds = false;
        convolver.offer(ConvolutionDSP::build(values, &impulse, reader->sampleRate, rate, "file"));
    }
    const auto ticksPerSecond = Time::getHighResolutionTicksPerSecond();
    std::array<float, 4> reduction{}, upward{};
    for (int offset = 0; offset < frames; offset += blockSize) {
        const int count = std::min(blockSize, frames - offset);
        while (nextChange < changes.size() && changes[nextChange].first <= offset) apply(changes[nextChange++].second);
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
    result->setProperty("correlation", processor.correlation());
    return var(result);
}
var runAnalysis(const var& request) {
    const auto type = request["type"].toString();
    const auto kind = type == analysisTypeName(AnalysisKind::equaliser) ? AnalysisKind::equaliser
        : type == analysisTypeName(AnalysisKind::loudness) ? AnalysisKind::loudness : AnalysisKind::spectrum;
    auto values = analysisDefaultValues(kind);
    const auto specs = analysisParameterSpecs(kind);
    if (const auto* parameters = request["parameters"].getDynamicObject())
        for (const auto& item : parameters->getProperties()) {
            const auto found = std::find_if(specs.begin(), specs.end(), [&](const auto& spec) { return item.name.toString() == spec.id; });
            check(found != specs.end(), "Unknown analysis parameter");
            const auto value = (float)item.value;
            check(std::isfinite(value) && value >= found->minimum && value <= found->maximum, "Analysis parameter out of range");
            values[(size_t)std::distance(specs.begin(), found)] = value;
        }
    const double rate = request.getProperty("sampleRate", 48000.0);
    const int blockSize = request.getProperty("blockSize", 128);
    check(rate >= 8000 && rate <= 192000 && blockSize > 0 && blockSize <= 8192, "Invalid processing configuration");
    MemoryBlock bytes;
    check(File(request["input"].toString()).loadFileAsData(bytes) && bytes.getSize() > 0
          && bytes.getSize() % (4*sizeof(float)) == 0, "Expected four-channel float32 input");
    const auto frames = (int)(bytes.getSize()/(4*sizeof(float)));
    const auto* input = static_cast<const float*>(bytes.getData());
    AudioBuffer<float> audio(2, blockSize), before(2, blockSize);
    std::vector<float> rendered((size_t)frames*2);
    std::vector<double> audioTimes;
    EqualiserDSP equaliser;
    equaliser.prepare(rate);
    AnalysisPipeline analysis(kind == AnalysisKind::loudness);
    analysis.prepare(rate);
    if (kind != AnalysisKind::loudness) {
        const size_t at = kind == AnalysisKind::equaliser ? analysisFirst : 0;
        analysis.configure({roundToInt(values[at]), roundToInt(values[at+5]), values[at+1], values[at+2],
            values[at+3] >= .5f, values[at+4] >= .5f, values[at+6] >= .5f});
        analysis.setSpectrumActive((bool)request.getProperty("spectrum", false));
    }
    const bool trace = request.getProperty("trace", false);
    Array<var> readings;
    double lastReading = -1;
    const auto scale = 1.e6/Time::getHighResolutionTicksPerSecond();
    for (int offset = 0; offset < frames; offset += blockSize) {
        const auto count = std::min(blockSize, frames-offset);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < count; ++i) {
            audio.setSample(c, i, input[(offset+i)*4+c]);
            before.setSample(c, i, input[(offset+i)*4+c]);
        }
        const auto started = Time::getHighResolutionTicks();
        if (kind == AnalysisKind::equaliser) equaliser.process(audio, count, values);
        analysis.process(before.getReadPointer(0), before.getReadPointer(1), audio.getReadPointer(0), audio.getReadPointer(1), count);
        const auto elapsed = (Time::getHighResolutionTicks()-started)*scale;
        if (offset >= blockSize*20 && count == blockSize) audioTimes.push_back(elapsed);
        analysis.drain();
        for (int c = 0; c < 2; ++c) for (int i = 0; i < count; ++i)
            rendered[(size_t)(offset+i)*2+(size_t)c] = audio.getSample(c, i);
        const auto& reading = analysis.loudness();
        if (trace && reading.seconds != lastReading) {
            readings.add(Array<var>{reading.seconds, reading.momentary, reading.shortTerm, reading.integrated, reading.range,
                                   reading.truePeak, reading.maximumMomentary, reading.maximumShortTerm});
            lastReading = reading.seconds;
        }
    }
    check(File(request["output"].toString()).replaceWithData(rendered.data(), rendered.size()*sizeof(float)), "Could not write analysis output");
    auto result = analysis.statistics();
    if (kind == AnalysisKind::equaliser) result.getDynamicObject()->setProperty("response", equaliserResponse(values, rate));
    std::sort(audioTimes.begin(), audioTimes.end());
    if (!audioTimes.empty()) {
        result.getDynamicObject()->setProperty("medianMicros", audioTimes[audioTimes.size()/2]);
        result.getDynamicObject()->setProperty("p95Micros", audioTimes[(audioTimes.size()-1)*95/100]);
        result.getDynamicObject()->setProperty("maximumMicros", audioTimes.back());
    }
    if (trace) {
        const File file(request["traceOutput"].toString());
        check(file.replaceWithText(JSON::toString(readings, true)), "Could not write loudness trace");
        result.getDynamicObject()->setProperty("trace", file.getFullPathName());
    }
    return result;
}
var specsOf(std::span<const ParameterSpec> specs) {
    Array<var> rows;
    for (const auto& spec : specs) {
        Array<var> choices;
        for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) choices.add(option);
        auto* row = new DynamicObject();
        row->setProperty("id", spec.id); row->setProperty("name", String::fromUTF8(spec.name));
        row->setProperty("minimum", spec.minimum); row->setProperty("maximum", spec.maximum);
        row->setProperty("default", spec.initial); row->setProperty("step", spec.step);
        row->setProperty("unit", String::fromUTF8(spec.unit)); row->setProperty("choices", choices);
        rows.add(var(row));
    }
    return rows;
}
/** {"devices": {type: {"name", "latencyNote", "parameters": [...]}}} for every built-in effect this fixture runs. */
var describe() {
    auto* devices = new DynamicObject();
    for (const auto kind : allDynamicsKinds) {
        auto* device = new DynamicObject();
        device->setProperty("name", String::fromUTF8(displayName(kind)));
        device->setProperty("parameters", specsOf(parameterSpecs(kind)));
        devices->setProperty(typeName(kind), var(device));
    }
    auto* equaliser = new DynamicObject();
    equaliser->setProperty("name", String::fromUTF8(analysisDisplayName(AnalysisKind::equaliser)));
    equaliser->setProperty("parameters", specsOf(analysisParameterSpecs(AnalysisKind::equaliser)));
    devices->setProperty(analysisTypeName(AnalysisKind::equaliser), var(equaliser));
    auto* result = new DynamicObject();
    result->setProperty("devices", var(devices));
    return var(result);
}
var run(const var& request) {
    const auto type = request["type"].toString();
    if (type == "describe") return describe();
    if (type == "afm_sampler" || type == "afm_drum_machine") return runSamplerFixture(request);
    if (type == "afm_synth") return runSynthFixture(request);
    if (type == "afm_multisample") return runMultisampleFixture(request);
    if (type == "afm_drumsynth") return runDrumSynthFixture(request);
    if (type == "afm_epiano") return runEPianoFixture(request);
    if (type == "afm_organ") return runOrganFixture(request);
    if (type == "afm_physmod") return runPhysModFixture(request);
    if (type == "afm_granular") return runGranularFixture(request);
    if (type == analysisTypeName(AnalysisKind::equaliser) || type == analysisTypeName(AnalysisKind::loudness)
        || type == analysisTypeName(AnalysisKind::spectrum)) return runAnalysis(request);
    return runDynamics(request);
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
