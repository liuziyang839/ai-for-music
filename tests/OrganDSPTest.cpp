// Offline fixture for afm_organ: renders the exact engine the host runs.
//   {"type": "afm_organ", "mode": "render" | "specs" | "presets", ...}
// render: sampleRate, blockSize, frames, preset (factory registration name), parameters {id: value},
//         events [{frame, type: on|off|cc|set|panic|allOff, note, number, value, id}], trace (bool: rotor speeds per block),
//         output (interleaved float32 stereo file). Returns peak, rms, finite, key counts, timings, trace.
// specs: the parameter table, the 91 wheel frequencies and the key x drawbar wheel table.
#include "../src/OrganDSP.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace juce;
using namespace afm::organ;
namespace {
void expect(bool valid, const String& reason) { if (!valid) throw std::runtime_error(reason.toStdString()); }
var obj() { return var(new DynamicObject()); }
void put(var& o, const char* key, const var& value) { o.getDynamicObject()->setProperty(key, value); }
}

juce::var runOrganFixture(const juce::var& request) {
    const auto mode = request.getProperty("mode", "render").toString();
    if (mode == "specs") {
        Array<var> rows, wheels, table;
        for (const auto& spec : parameterSpecs()) {
            Array<var> choices;
            for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) choices.add(option);
            auto row = obj();
            put(row, "id", spec.id); put(row, "name", String::fromUTF8(spec.name)); put(row, "minimum", spec.minimum);
            put(row, "maximum", spec.maximum); put(row, "initial", spec.initial); put(row, "step", spec.step);
            put(row, "unit", String::fromUTF8(spec.unit)); put(row, "choices", choices);
            rows.add(row);
        }
        for (int w = 1; w <= wheelCount; ++w) wheels.add(wheelFrequency(w));
        for (int k = 0; k < keyCount; ++k) {
            Array<var> row;
            for (int d = 0; d < drawbarCount; ++d) row.add(wheelFor(k, d));
            table.add(row);
        }
        auto result = obj();
        put(result, "parameterCount", (int)parameterCount); put(result, "specs", rows); put(result, "wheels", wheels);
        put(result, "keyWheels", table); put(result, "lowestNote", lowestNote); put(result, "keyCount", keyCount);
        return result;
    }
    if (mode == "presets") {
        Array<var> rows, problems;
        for (const auto& sound : factorySounds()) {
            auto row = obj();
            put(row, "name", String::fromUTF8(sound.name)); put(row, "category", String::fromUTF8(sound.category));
            String bars;
            for (int d = 0; d < drawbarCount; ++d) bars << String((int)sound.values[(size_t)(db16 + d)]);
            put(row, "drawbars", bars);
            rows.add(row);
        }
        for (const auto& problem : factorySoundProblems()) problems.add(String::fromUTF8(problem.c_str()));
        auto result = obj();
        put(result, "presets", rows); put(result, "problems", problems);
        return result;
    }
    expect(mode == "render", "Unknown afm_organ fixture mode " + mode);
    const double rate = request.getProperty("sampleRate", 48000.0);
    const int frames = request.getProperty("frames", 48000), block = request.getProperty("blockSize", 128);
    expect(rate >= 8000 && rate <= 192000 && frames > 0 && frames <= rate * 120 && block > 0 && block <= 8192, "Invalid fixture configuration");
    Settings settings = defaultSettings();
    if (request.hasProperty("preset")) {
        const auto wanted = request["preset"].toString();
        bool found = false;
        for (const auto& sound : factorySounds()) if (String::fromUTF8(sound.name) == wanted) { settings = sound.values; found = true; }
        expect(found, "Unknown factory registration " + wanted);
    }
    const auto setValue = [&](const String& id, float value) {
        const auto index = parameterIndex(id.toStdString());
        expect(index >= 0, "Unknown organ parameter " + id);
        const auto& spec = parameterSpecs()[(size_t)index];
        expect(std::isfinite(value) && value >= spec.minimum && value <= spec.maximum, "Parameter out of range: " + id);
        settings[(size_t)index] = value;
    };
    if (const auto* values = request["parameters"].getDynamicObject())
        for (const auto& field : values->getProperties()) setValue(field.name.toString(), (float)field.value);
    struct Event { int frame; String type; int note, number; float value; String id; };
    std::vector<Event> events;
    if (const auto* list = request["events"].getArray())
        for (const auto& item : *list) events.push_back({(int)item["frame"], item.getProperty("type", "on").toString(),
            (int)item.getProperty("note", 60), (int)item.getProperty("number", 1), (float)item.getProperty("value", 0.0),
            item.getProperty("id", "").toString()});
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    const bool wantTrace = request.getProperty("trace", false);
    OrganEngine engine;
    engine.prepare(rate);
    std::vector<float> left((size_t)frames), right((size_t)frames), interleaved((size_t)frames * 2);
    std::vector<double> timings;
    Array<var> trace;
    int maxKeys = 0;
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
            if (event.type == "on") engine.noteOn(event.note, 1.0f, settings);
            else if (event.type == "off") engine.noteOff(event.note);
            else if (event.type == "cc") { if (event.number == 1) engine.modWheel((int)event.value); }
            else if (event.type == "set") setValue(event.id, event.value);
            else if (event.type == "panic") engine.reset();
            else if (event.type == "allOff") engine.allNotesOff();
            else expect(false, "Unknown event type " + event.type);
        }
        if (rendered < count) engine.render(left.data() + offset + rendered, right.data() + offset + rendered, count - rendered, settings);
        const auto elapsed = Time::getHighResolutionTicks() - begin;
        if (count == block) timings.push_back((double)elapsed * 1.0e6 / (double)ticks);
        maxKeys = std::max(maxKeys, engine.heldKeys());
        if (wantTrace) trace.add(Array<var>{(offset + count) / rate, engine.hornSpeed(), engine.drumSpeed(), engine.percussionLevel()});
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
    Array<var> down;
    for (const auto note : engine.keysDown()) down.add(note);
    put(result, "frames", frames); put(result, "finite", finite); put(result, "peak", peakValue);
    put(result, "rms", std::sqrt(sumSquares / std::max(1, frames * 2))); put(result, "maxKeys", maxKeys);
    put(result, "keysDown", down); put(result, "hornHz", engine.hornSpeed()); put(result, "drumHz", engine.drumSpeed());
    if (wantTrace) put(result, "trace", trace);
    put(result, "blockMicrosMedian", timings.empty() ? 0.0 : timings[timings.size() / 2]);
    put(result, "blockMicrosBudget", block / rate * 1.0e6);
    return result;
}
