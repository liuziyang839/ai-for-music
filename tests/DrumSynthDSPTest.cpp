// Offline fixture for afm_drumsynth: renders the exact engine the host runs.
//   {"type": "afm_drumsynth", "mode": "render" | "specs" | "presets", ...}
// render: sampleRate, blockSize, frames, preset (factory kit name), parameters {id: value},
//         events [{frame, type: on|set|panic, note | drum (index or id), velocity, id, value}],
//         output (interleaved float32 stereo file). Returns peak, rms, finite, hits, timings.
#include "../src/DrumSynthDSP.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace juce;
using namespace afm::drumsynth;
namespace {
void expect(bool valid, const String& reason) { if (!valid) throw std::runtime_error(reason.toStdString()); }
var obj() { return var(new DynamicObject()); }
void put(var& o, const char* key, const var& value) { o.getDynamicObject()->setProperty(key, value); }
int drumOf(const var& item) {
    if (!item.hasProperty("drum")) return -1;
    const auto value = item["drum"];
    if (value.isString()) {
        for (int d = 0; d < drumCount; ++d) if (value.toString() == drumId(d)) return d;
        throw std::runtime_error(("Unknown drum " + value.toString()).toStdString());
    }
    return (int)value;
}
}

juce::var runDrumSynthFixture(const juce::var& request) {
    const auto mode = request.getProperty("mode", "render").toString();
    if (mode == "specs") {
        Array<var> rows, drums;
        for (const auto& spec : parameterSpecs()) {
            Array<var> choices;
            for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) choices.add(option);
            auto row = obj();
            put(row, "id", spec.id); put(row, "name", String::fromUTF8(spec.name)); put(row, "minimum", spec.minimum);
            put(row, "maximum", spec.maximum); put(row, "initial", spec.initial); put(row, "step", spec.step);
            put(row, "unit", String::fromUTF8(spec.unit)); put(row, "choices", choices);
            rows.add(row);
        }
        for (int d = 0; d < drumCount; ++d) {
            auto row = obj();
            put(row, "id", drumId(d)); put(row, "name", String::fromUTF8(drumName(d))); put(row, "note", noteForDrum(d));
            put(row, "sweep", usesField(d, sweep));
            drums.add(row);
        }
        auto result = obj();
        put(result, "parameterCount", (int)parameterCount); put(result, "specs", rows); put(result, "drums", drums);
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
    expect(mode == "render", "Unknown afm_drumsynth fixture mode " + mode);
    const double rate = request.getProperty("sampleRate", 48000.0);
    const int frames = request.getProperty("frames", 48000), block = request.getProperty("blockSize", 128);
    expect(rate >= 8000 && rate <= 192000 && frames > 0 && frames <= rate * 120 && block > 0 && block <= 8192, "Invalid fixture configuration");
    Settings settings = defaultSettings();
    if (request.hasProperty("preset")) {
        const auto wanted = request["preset"].toString();
        bool found = false;
        for (const auto& sound : factorySounds()) if (String::fromUTF8(sound.name) == wanted) { settings = sound.values; found = true; }
        expect(found, "Unknown factory kit " + wanted);
    }
    const auto setValue = [&](const String& id, float value) {
        const auto index = parameterIndex(id.toStdString());
        expect(index >= 0, "Unknown drum synth parameter " + id);
        const auto& spec = parameterSpecs()[(size_t)index];
        expect(std::isfinite(value) && value >= spec.minimum && value <= spec.maximum, "Parameter out of range: " + id);
        settings[(size_t)index] = value;
    };
    if (const auto* values = request["parameters"].getDynamicObject())
        for (const auto& field : values->getProperties()) setValue(field.name.toString(), (float)field.value);
    struct Event { int frame; String type; int note, drum; float velocity, value; String id; };
    std::vector<Event> events;
    if (const auto* list = request["events"].getArray())
        for (const auto& item : *list) events.push_back({(int)item["frame"], item.getProperty("type", "on").toString(),
            (int)item.getProperty("note", -1), drumOf(item), (float)item.getProperty("velocity", 1.0), (float)item.getProperty("value", 0.0),
            item.getProperty("id", "").toString()});
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    DrumEngine engine;
    engine.prepare(rate);
    std::vector<float> left((size_t)frames), right((size_t)frames), interleaved((size_t)frames * 2);
    std::vector<double> timings;
    int maxVoices = 0;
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
            if (event.type == "on") {
                if (event.drum >= 0) engine.trigger(event.drum, event.velocity, settings);
                else engine.noteOn(event.note, event.velocity, settings);
            } else if (event.type == "set") setValue(event.id, event.value);
            else if (event.type == "panic") engine.reset();
            else expect(false, "Unknown event type " + event.type);
        }
        if (rendered < count) engine.render(left.data() + offset + rendered, right.data() + offset + rendered, count - rendered, settings);
        const auto elapsed = Time::getHighResolutionTicks() - begin;
        if (count == block) timings.push_back((double)elapsed * 1.0e6 / (double)ticks);
        maxVoices = std::max(maxVoices, engine.activeVoices());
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
    Array<var> hits;
    for (const auto h : engine.hits()) hits.add((int)h);
    put(result, "frames", frames); put(result, "finite", finite); put(result, "peak", peakValue);
    put(result, "rms", std::sqrt(sumSquares / std::max(1, frames * 2))); put(result, "maxVoices", maxVoices);
    put(result, "activeVoicesAtEnd", engine.activeVoices()); put(result, "hits", hits);
    put(result, "blockMicrosMedian", timings.empty() ? 0.0 : timings[timings.size() / 2]);
    put(result, "blockMicrosBudget", block / rate * 1.0e6);
    return result;
}
