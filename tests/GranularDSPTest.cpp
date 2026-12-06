// Offline fixture for afm_granular: renders the exact engine the host runs.
//   {"type": "afm_granular", "mode": "render" | "specs" | "presets" | "source", ...}
// source: writes built-in source `source` at sampleRate to `output` (float32 mono); returns its length and overview.
// render also takes `loaded`: {hz, seconds, rate} a sine file stand-in fed through resampleSource as the imported audio.
// render: sampleRate, blockSize, frames, preset (factory sound name), parameters {id: value},
//         events [{frame, type: on|off|pedal|set|panic|allOff, note, velocity, down, id, value}],
//         output (interleaved float32 stereo file). Returns peak, rms, finite, voice counts, timings, sounding notes.
#include "../src/GranularDSP.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace juce;
using namespace afm::granular;
namespace {
void expect(bool valid, const String& reason) { if (!valid) throw std::runtime_error(reason.toStdString()); }
var obj() { return var(new DynamicObject()); }
void put(var& o, const char* key, const var& value) { o.getDynamicObject()->setProperty(key, value); }
}

juce::var runGranularFixture(const juce::var& request) {
    const auto mode = request.getProperty("mode", "render").toString();
    if (mode == "specs") {
        Array<var> rows;
        for (const auto& spec : parameterSpecs()) {
            Array<var> choices;
            for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) choices.add(option);
            auto row = obj();
            put(row, "id", spec.id); put(row, "name", String::fromUTF8(spec.name)); put(row, "minimum", spec.minimum);
            put(row, "maximum", spec.maximum); put(row, "initial", spec.initial); put(row, "step", spec.step);
            put(row, "unit", String::fromUTF8(spec.unit)); put(row, "choices", choices);
            rows.add(row);
        }
        Array<var> sources;
        for (int m = 0; m < sourceCount; ++m) sources.add(String::fromUTF8(sourceName(m)));
        auto result = obj();
        put(result, "parameterCount", (int)parameterCount); put(result, "specs", rows); put(result, "sources", sources);
        put(result, "polyphony", polyphony); put(result, "maxGrains", maxGrains); put(result, "toneCorner", toneCorner);
        put(result, "rootHz", rootHz); put(result, "sweepLowHz", sweepLowHz); put(result, "sweepRatio", sweepRatio);
        return result;
    }
    if (mode == "presets") {
        Array<var> rows, problems;
        for (const auto& sound : factorySounds()) {
            auto row = obj();
            put(row, "name", String::fromUTF8(sound.name)); put(row, "category", String::fromUTF8(sound.category));
            rows.add(row);
        }
        for (const auto& problem : factorySoundProblems()) problems.add(String::fromUTF8(problem.c_str()));
        auto result = obj();
        put(result, "presets", rows); put(result, "problems", problems);
        return result;
    }
    if (mode == "source") {
        const double rate = request.getProperty("sampleRate", 48000.0);
        const int which = request.getProperty("source", 0);
        expect(which >= 0 && which < loaded, "source must be a built-in source");
        const auto samples = builtinSource(which, rate);
        auto result = obj();
        put(result, "length", (int)samples.size());
        if (request.hasProperty("output")) {
            const File destination(request["output"].toString());
            expect(destination.replaceWithData(samples.data(), samples.size() * sizeof(float)), "Could not write output");
        }
        return result;
    }
    expect(mode == "render", "Unknown afm_granular fixture mode " + mode);
    const double rate = request.getProperty("sampleRate", 48000.0);
    const int frames = request.getProperty("frames", 48000), block = request.getProperty("blockSize", 128);
    expect(rate >= 8000 && rate <= 192000 && frames > 0 && frames <= rate * 120 && block > 0 && block <= 8192, "Invalid fixture configuration");
    Settings settings = defaultSettings();
    if (request.hasProperty("preset")) {
        const auto wanted = request["preset"].toString();
        bool found = false;
        for (const auto& sound : factorySounds()) if (String::fromUTF8(sound.name) == wanted) { settings = sound.values; found = true; }
        expect(found, "Unknown factory sound " + wanted);
    }
    const auto setValue = [&](const String& id, float value) {
        const auto index = parameterIndex(id.toStdString());
        expect(index >= 0, "Unknown granular parameter " + id);
        const auto& spec = parameterSpecs()[(size_t)index];
        expect(std::isfinite(value) && value >= spec.minimum && value <= spec.maximum, "Parameter out of range: " + id);
        settings[(size_t)index] = value;
    };
    if (const auto* values = request["parameters"].getDynamicObject())
        for (const auto& field : values->getProperties()) setValue(field.name.toString(), (float)field.value);
    struct Event { int frame; String type; int note; float velocity, value; bool down; String id; };
    std::vector<Event> events;
    if (const auto* list = request["events"].getArray())
        for (const auto& item : *list) events.push_back({(int)item["frame"], item.getProperty("type", "on").toString(),
            (int)item.getProperty("note", 60), (float)item.getProperty("velocity", 1.0), (float)item.getProperty("value", 0.0),
            (bool)item.getProperty("down", true), item.getProperty("id", "").toString()});
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    GranularEngine engine;
    engine.prepare(rate);
    if (request.hasProperty("loaded")) {
        const auto& l = request["loaded"];
        const double hz = l.getProperty("hz", 1000.0), seconds = l.getProperty("seconds", 2.0), fileRate = l.getProperty("rate", 44100.0);
        std::vector<std::vector<float>> channels(2, std::vector<float>((size_t)(seconds * fileRate)));
        for (size_t i = 0; i < channels[0].size(); ++i) channels[0][i] = channels[1][i] = (float)(.5 * std::sin(2 * 3.141592653589793 * hz * (double)i / fileRate));
        auto buffer = std::make_shared<SourceBuffer>();
        buffer->samples = resampleSource(channels, fileRate, rate);
        buffer->name = "test";
        engine.setLoaded(buffer);
    }
    std::vector<float> left((size_t)frames), right((size_t)frames), interleaved((size_t)frames * 2);
    std::vector<double> timings;
    int maxVoices = 0, maxGrainCount = 0;
    size_t next = 0;
    const auto ticks = Time::getHighResolutionTicksPerSecond();
    for (int offset = 0; offset < frames; offset += block) {
        const auto count = std::min(block, frames - offset);
        const auto begin = Time::getHighResolutionTicks();
        int rendered = 0;
        while (next < events.size() && events[next].frame < offset + count) {
            const auto& event = events[next++];
            const auto at = jlimit(0, count, event.frame - offset);
            if (at > rendered) { engine.render(left.data() + offset + rendered, right.data() + offset + rendered, at - rendered, settings); rendered = at; }
            if (event.type == "on") engine.noteOn(event.note, event.velocity, settings);
            else if (event.type == "off") engine.noteOff(event.note);
            else if (event.type == "pedal") engine.sustain(event.down);
            else if (event.type == "set") setValue(event.id, event.value);
            else if (event.type == "panic") engine.reset();
            else if (event.type == "allOff") engine.allNotesOff();
            else expect(false, "Unknown event type " + event.type);
        }
        if (rendered < count) engine.render(left.data() + offset + rendered, right.data() + offset + rendered, count - rendered, settings);
        const auto elapsed = Time::getHighResolutionTicks() - begin;
        if (count == block) timings.push_back((double)elapsed * 1.0e6 / (double)ticks);
        maxVoices = std::max(maxVoices, engine.activeVoices());
        maxGrainCount = std::max(maxGrainCount, engine.activeGrains());
    }
    double sumSquares = 0;
    float peakValue = 0;
    bool finite = true;
    for (int i = 0; i < frames; ++i) {
        interleaved[(size_t)i * 2] = left[(size_t)i];
        interleaved[(size_t)i * 2 + 1] = right[(size_t)i];
        for (const auto v : {left[(size_t)i], right[(size_t)i]}) {
            if (!std::isfinite(v)) finite = false;
            peakValue = std::max(peakValue, std::abs(v));
            sumSquares += (double)v * v;
        }
    }
    auto result = obj();
    if (request.hasProperty("output")) {
        const File destination(request["output"].toString());
        expect(destination.replaceWithData(interleaved.data(), interleaved.size() * sizeof(float)), "Could not write output");
        put(result, "output", destination.getFullPathName());
    }
    std::sort(timings.begin(), timings.end());
    Array<var> sounding;
    for (const auto& [note, level] : engine.sounding()) sounding.add(Array<var>{note, level});
    put(result, "frames", frames); put(result, "finite", finite); put(result, "peak", peakValue);
    put(result, "rms", std::sqrt(sumSquares / std::max(1, frames * 2))); put(result, "maxVoices", maxVoices);
    put(result, "activeVoicesAtEnd", engine.activeVoices()); put(result, "maxGrains", maxGrainCount);
    put(result, "sourceSeconds", engine.sourceSeconds(settings)); put(result, "sounding", sounding); put(result, "pedal", engine.pedal());
    put(result, "blockMicrosMedian", timings.empty() ? 0.0 : timings[timings.size() / 2]);
    put(result, "blockMicrosBudget", block / rate * 1.0e6);
    return result;
}
