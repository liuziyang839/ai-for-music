#include "../src/SamplerDSP.h"
#include <stdexcept>

using namespace juce;
using namespace afm::builtin;
namespace {
void expect(bool valid, const char* reason) { if (!valid) throw std::runtime_error(reason); }
void setValues(SamplerValues& values, const var& input, bool drums) {
    if (const auto* object = input.getDynamicObject()) for (const auto& field : object->getProperties()) {
        const auto specs = samplerPadSpecs(drums);
        const auto found = std::find_if(specs.begin(), specs.end(), [&](const auto& spec) { return field.name.toString() == spec.id; });
        expect(found != specs.end(), "Unknown sampler parameter");
        const auto value = (float)field.value;
        expect(std::isfinite(value) && value >= found->minimum && value <= found->maximum, "Sampler parameter out of range");
        values[(size_t)std::distance(specs.begin(), found)] = value;
    }
}
}
juce::var runSamplerFixture(const juce::var& request) {
    const bool drums = request["type"].toString() == "afm_drum_machine";
    const double rate = request.getProperty("sampleRate", 48000.0);
    const int frames = request.getProperty("frames", 48000), block = request.getProperty("blockSize", 128);
    const int channels = request.getProperty("channels", 2);
    expect(rate >= 8000 && rate <= 192000 && frames > 0 && frames <= rate * 10 && block > 0 && block <= 8192
        && channels > 0 && channels <= 64, "Invalid sampler fixture configuration");
    SamplerControls controls;
    for (auto& values : controls) values = samplerDefaults(drums);
    SamplerGlobals global{16, 0, 0};
    if (const auto* values = request["global"].getDynamicObject()) {
        const auto specs = samplerGlobalSpecs();
        for (const auto& field : values->getProperties()) for (size_t i = 0; i < specs.size(); ++i)
            if (field.name.toString() == specs[i].id) global[i] = (float)field.value;
    }
    std::array<AudioBuffer<float>, samplerPads> samples;
    std::array<SampleView, samplerPads> sources;
    Array<var> roots;
    const auto* pads = request["pads"].getArray();
    expect(pads && pads->size() <= samplerPads, "Expected sampler pads");
    for (const auto& pad : *pads) {
        const int slot = pad.getProperty("slot", 0);
        expect(isPositiveAndBelow(slot, samplerPads), "Invalid sampler slot");
        MemoryBlock data;
        expect(File(pad["input"].toString()).loadFileAsData(data) && data.getSize() > 0 && data.getSize() % (2 * sizeof(float)) == 0,
            "Expected stereo float32 sample data");
        auto& audio = samples[(size_t)slot];
        const auto count = (int)(data.getSize() / (2 * sizeof(float)));
        audio.setSize(2, count);
        const auto* source = (const float*)data.getData();
        for (int channel = 0; channel < 2; ++channel) for (int i = 0; i < count; ++i) audio.setSample(channel, i, source[i * 2 + channel]);
        sources[(size_t)slot] = {audio.getReadPointer(0), audio.getReadPointer(1), count, (double)pad.getProperty("sampleRate", rate)};
        setValues(controls[(size_t)slot], pad["parameters"], drums);
        const auto root = detectSampleRoot(audio, sources[(size_t)slot].rate);
        auto* result = new DynamicObject();
        result->setProperty("slot", slot); result->setProperty("note", root.note);
        result->setProperty("frequency", root.frequency); result->setProperty("confidence", root.confidence);
        roots.add(var(result));
    }
    SamplerEngine engine;
    engine.prepare(rate);
    AudioBuffer<float> audio(channels, block);
    std::vector<float> output((size_t)frames * channels);
    std::vector<var> events;
    if (const auto* list = request["events"].getArray()) for (const auto& event : *list) events.push_back(event);
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return (int)a["frame"] < (int)b["frame"]; });
    size_t eventIndex = 0;
    std::vector<double> timings;
    const bool trace = request.getProperty("trace", false);
    const int renderBlock = trace ? 1 : block;
    std::vector<float> envelopes(trace ? (size_t)frames * 2 : 0);
    for (int offset = 0; offset < frames; offset += renderBlock) {
        const int count = std::min(renderBlock, frames - offset);
        audio.clear();
        int rendered = 0;
        const auto started = Time::getHighResolutionTicks();
        while (eventIndex < events.size() && (int)events[eventIndex]["frame"] < offset + count) {
            const auto& event = events[eventIndex++];
            const int at = jlimit(rendered, count, (int)event["frame"] - offset);
            engine.render(audio, rendered, at - rendered, controls, global);
            rendered = at;
            const int slot = event.getProperty("slot", 0), note = event.getProperty("note", 60), channel = event.getProperty("channel", 1);
            expect(isPositiveAndBelow(slot, samplerPads), "Invalid event slot");
            const auto kind = event["kind"].toString();
            if (kind == "on") engine.noteOn(slot, sources[(size_t)slot], note, channel, (float)event.getProperty("velocity", 1.0), controls, global);
            else if (kind == "off") engine.noteOff(note, channel, controls);
            else if (kind == "control") setValues(controls[(size_t)slot], event["parameters"], drums);
            else engine.allNotesOff();
        }
        engine.render(audio, rendered, count - rendered, controls, global);
        if (trace) {
            const auto levels = engine.envelopeLevels((int)request.getProperty("traceSlot", 0));
            envelopes[(size_t)offset * 2] = levels[0]; envelopes[(size_t)offset * 2 + 1] = levels[1];
        }
        if (offset >= block * 20 && count == block)
            timings.push_back((Time::getHighResolutionTicks() - started) * 1.e6 / Time::getHighResolutionTicksPerSecond());
        for (int i = 0; i < count; ++i) for (int channel = 0; channel < channels; ++channel)
            output[(size_t)(offset + i) * channels + channel] = audio.getSample(channel, i);
    }
    expect(File(request["output"].toString()).replaceWithData(output.data(), output.size() * sizeof(float)), "Could not write sampler output");
    if (trace) expect(File(request["traceOutput"].toString()).replaceWithData(envelopes.data(), envelopes.size() * sizeof(float)), "Could not write sampler envelope trace");
    auto* result = new DynamicObject();
    result->setProperty("roots", roots); result->setProperty("activeVoices", engine.activeVoices());
    result->setProperty("latencySamples", 0); result->setProperty("frames", frames); result->setProperty("blockSize", block);
    if (!timings.empty()) {
        std::sort(timings.begin(), timings.end());
        result->setProperty("medianMicros", timings[timings.size() / 2]);
        result->setProperty("p95Micros", timings[(timings.size() - 1) * 95 / 100]);
        result->setProperty("maximumMicros", timings.back());
    }
    return var(result);
}
