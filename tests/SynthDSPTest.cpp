// Offline fixture for afm_synth: renders the exact SynthEngine the host runs.
//   {"type": "afm_synth", "mode": "render" | "specs" | "presets" | "wavetable" | "curve" | "scope" | "randomize" | "match" | "distance", ...}
// scope: shape (sine | saw | noise | silence), hz, sampleRate, count, offset (samples dropped from the front), points -> hz, values
// randomize: preset/parameters, amount, style, groups, seed -> parameters, peak
// match/distance: audioRaw (float32 stereo), audioRate, evaluations, note, seconds, threads, seed (+ preset/parameters for distance)
// render: sampleRate, blockSize, frames, bpm, playing, preset (factory name),
//         parameters {id: value}, events [{frame, type: on|off|bend|wheel|pressure|pedal|allOff|panic,
//         note, velocity, value}], output (interleaved float32 stereo file).
#include "../src/SynthDSP.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

using namespace juce;
using namespace afm::synth;
namespace {
void expect(bool valid, const String& reason) { if (!valid) throw std::runtime_error(reason.toStdString()); }

var specsReport() {
    Array<var> rows;
    for (const auto& spec : parameterSpecs()) {
        Array<var> choices;
        for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) choices.add(option);
        rows.add(var(new DynamicObject()));
        auto* row = rows.getReference(rows.size() - 1).getDynamicObject();
        row->setProperty("id", spec.id); row->setProperty("name", String::fromUTF8(spec.name));
        row->setProperty("minimum", spec.minimum); row->setProperty("maximum", spec.maximum);
        row->setProperty("initial", spec.initial); row->setProperty("step", spec.step);
        row->setProperty("unit", String::fromUTF8(spec.unit)); row->setProperty("choices", choices);
    }
    auto result = var(new DynamicObject());
    result.getDynamicObject()->setProperty("parameterCount", parameterCount);
    result.getDynamicObject()->setProperty("specs", rows);
    return result;
}

var presetsReport() {
    Array<var> rows, problems;
    for (const auto& sound : factorySounds()) {
        auto row = var(new DynamicObject());
        row.getDynamicObject()->setProperty("name", String::fromUTF8(sound.name));
        row.getDynamicObject()->setProperty("category", String::fromUTF8(sound.category));
        rows.add(row);
    }
    for (const auto& problem : factorySoundProblems()) problems.add(String::fromUTF8(problem.c_str()));
    auto result = var(new DynamicObject());
    result.getDynamicObject()->setProperty("presets", rows);
    result.getDynamicObject()->setProperty("problems", problems);
    return result;
}

std::vector<std::vector<float>> matrix(const var& rows) {
    std::vector<std::vector<float>> result;
    if (const auto* list = rows.getArray()) for (const auto& row : *list) {
        std::vector<float> values;
        if (const auto* items = row.getArray()) for (const auto& v : *items) values.push_back((float)(double)v);
        result.push_back(std::move(values));
    }
    return result;
}

// {"points": [[x, y, bend], ...]} or {"steps": [...], "glide"}
std::shared_ptr<const LfoCurve> buildCurve(const var& spec) {
    if (spec.hasProperty("steps")) {
        std::vector<float> steps;
        for (const auto& v : *spec["steps"].getArray()) steps.push_back((float)(double)v);
        return LfoCurve::fromSteps(steps, (float)(double)spec.getProperty("glide", 0.0));
    }
    std::vector<CurvePoint> points;
    for (const auto& row : *spec["points"].getArray()) {
        const auto* p = row.getArray();
        expect(p && p->size() >= 2, "Curve points are [x, y, bend?]");
        points.push_back({(float)(double)(*p)[0], (float)(double)(*p)[1], p->size() > 2 ? (float)(double)(*p)[2] : 0.0f});
    }
    return LfoCurve::fromPoints(std::move(points));
}

// {"oscillator", "cycles" | "harmonics" (+ "phases") | "audio" (WAV path, "mode": pitched|windows, "windowSamples", "frequency")}
std::shared_ptr<const UserWavetable> buildTable(const var& spec, var& report) {
    if (spec.hasProperty("cycles")) return UserWavetable::fromCycles(matrix(spec["cycles"]), "cycles");
    if (spec.hasProperty("harmonics")) return UserWavetable::fromHarmonics(matrix(spec["harmonics"]), matrix(spec["phases"]), "harmonics");
    const File file(spec["audio"].toString());
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
    expect(reader != nullptr, "Could not read wavetable audio");
    AudioBuffer<float> audio((int)reader->numChannels, (int)reader->lengthInSamples);
    reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
    std::vector<float> mono((size_t)audio.getNumSamples());
    for (int c = 0; c < audio.getNumChannels(); ++c)
        for (int i = 0; i < audio.getNumSamples(); ++i) mono[(size_t)i] += audio.getSample(c, i) / audio.getNumChannels();
    UserWavetable::AudioReport info;
    const auto mode = spec.getProperty("mode", "pitched").toString() == "windows" ? UserWavetable::Import::windows : UserWavetable::Import::pitched;
    auto table = UserWavetable::fromAudio(mono.data(), (int)mono.size(), reader->sampleRate, mode,
        (int)spec.getProperty("windowSamples", 0), (double)spec.getProperty("frequency", 0.0), "audio", &info);
    report = var(new DynamicObject());
    report.getDynamicObject()->setProperty("frequency", info.frequency);
    report.getDynamicObject()->setProperty("confidence", info.confidence);
    report.getDynamicObject()->setProperty("windowSamples", info.windowSamples);
    report.getDynamicObject()->setProperty("fellBack", info.fellBack);
    return table;
}

Settings requestSettings(const var& request) {
    Settings settings = defaultSettings();
    if (request.hasProperty("preset")) {
        const auto wanted = request["preset"].toString();
        bool found = false;
        for (const auto& sound : factorySounds()) if (String::fromUTF8(sound.name) == wanted) { settings = sound.values; found = true; }
        expect(found, "Unknown factory sound " + wanted);
    }
    if (const auto* values = request["parameters"].getDynamicObject())
        for (const auto& field : values->getProperties()) {
            const auto index = parameterIndex(field.name.toString().toStdString());
            expect(index >= 0, "Unknown synth parameter " + field.name.toString());
            const auto& spec = parameterSpecs()[(size_t)index];
            const auto value = (float)field.value;
            expect(std::isfinite(value) && value >= spec.minimum && value <= spec.maximum, "Synth parameter out of range: " + field.name.toString());
            settings[(size_t)index] = value;
        }
    return settings;
}

var settingsObject(const Settings& settings) {
    auto result = var(new DynamicObject());
    const auto specs = parameterSpecs();
    for (size_t i = 0; i < specs.size(); ++i) result.getDynamicObject()->setProperty(specs[i].id, settings[i]);
    return result;
}

// {"audioRaw": interleaved float32 stereo file} -> mono samples
std::vector<float> requestAudio(const var& request) {
    MemoryBlock data;
    expect(File(request["audioRaw"].toString()).loadFileAsData(data) && data.getSize() >= 8, "Could not read audioRaw");
    const auto* samples = static_cast<const float*>(data.getData());
    const auto frames = data.getSize() / sizeof(float) / 2;
    std::vector<float> mono(frames);
    for (size_t i = 0; i < frames; ++i) mono[i] = .5f * (samples[2 * i] + samples[2 * i + 1]);
    return mono;
}
}

juce::var runSynthFixture(const juce::var& request) {
    const auto mode = request.getProperty("mode", "render").toString();
    if (mode == "specs") return specsReport();
    if (mode == "presets") return presetsReport();
    if (mode == "curve") {
        std::shared_ptr<const LfoCurve> curve;
        try { curve = buildCurve(request); }
        catch (const std::invalid_argument& error) { throw std::runtime_error(std::string("Curve rejected: ") + error.what()); }
        Array<var> values;
        const int count = request.getProperty("samples", 101);
        for (int i = 0; i < count; ++i) values.add(curve->value((float)i / (float)(count - 1)));
        auto result = var(new DynamicObject());
        result.getDynamicObject()->setProperty("values", values);
        return result;
    }
    if (mode == "scope") {
        const double rate = request.getProperty("sampleRate", 48000.0), hz = request.getProperty("hz", 220.0);
        const auto shape = request.getProperty("shape", "sine").toString();
        const int count = request.getProperty("count", 2048), offset = request.getProperty("offset", 0);
        std::vector<float> signal((size_t)(count + offset));
        Random random(3);
        for (size_t i = 0; i < signal.size(); ++i) {
            const auto phase = std::fmod((double)i * hz / rate, 1.0);
            signal[i] = shape == "saw" ? (float)(phase - .5) : shape == "silence" ? 0.0f
                : shape == "noise" ? random.nextFloat() - .5f : (float)(.5 * std::sin(MathConstants<double>::twoPi * phase));
        }
        const auto trace = scopeTrace(signal.data() + offset, count, rate, request.getProperty("points", 192));
        Array<var> values;
        for (const auto value : trace.values) values.add(value);
        auto result = var(new DynamicObject());
        result.getDynamicObject()->setProperty("hz", trace.hz);
        result.getDynamicObject()->setProperty("values", values);
        return result;
    }
    if (mode == "wavetable") {
        const int table = request.getProperty("table", 0), level = request.getProperty("level", 0);
        expect(isPositiveAndBelow(table, tableCount) && isPositiveAndBelow(level, tableLevels), "Invalid wavetable request");
        const auto& tables = Wavetables::get();
        std::vector<float> data;
        for (int f = 0; f < tableFrames; ++f) {
            const auto* frame = tables.frame(table, f, level);
            data.insert(data.end(), frame, frame + tableSize);
        }
        const File destination(request["output"].toString());
        expect(destination.replaceWithData(data.data(), data.size() * sizeof(float)), "Could not write wavetable");
        auto result = var(new DynamicObject());
        result.getDynamicObject()->setProperty("frames", tableFrames);
        result.getDynamicObject()->setProperty("size", tableSize);
        return result;
    }
    if (mode == "randomize") {
        RandomOptions options;
        options.amount = (float)(double)request.getProperty("amount", 1.0);
        options.seed = (uint32_t)(int)request.getProperty("seed", 1);
        const auto style = request.getProperty("style", "any").toString();
        const std::pair<const char*, RandomStyle> styles[]{{"any", RandomStyle::any}, {"bass", RandomStyle::bass}, {"lead", RandomStyle::lead},
            {"pad", RandomStyle::pad}, {"pluck", RandomStyle::pluck}, {"keys", RandomStyle::keys}, {"fx", RandomStyle::fx}};
        for (const auto& [name, value] : styles) if (style == name) options.style = value;
        if (const auto* groups = request["groups"].getArray()) {
            const std::pair<const char*, unsigned> names[]{{"osc", groupOsc}, {"filter", groupFilter}, {"env", groupEnv}, {"lfo", groupLfo},
                {"matrix", groupMatrix}, {"fx", groupFx}, {"voice", groupVoice}};
            options.groups = 0;
            for (const auto& item : *groups) for (const auto& [name, bit] : names) if (item.toString() == name) options.groups |= bit;
        }
        const auto next = randomize(requestSettings(request), options);
        auto result = var(new DynamicObject());
        result.getDynamicObject()->setProperty("parameters", settingsObject(next));
        result.getDynamicObject()->setProperty("peak", renderPeak(next));
        return result;
    }
    if (mode == "balance") {  // master that brings a preset (or parameters) to -6 dBFS
        auto settings = requestSettings(request);
        balanceLevel(settings, (float)(double)request.getProperty("targetDb", -6.0));
        auto result = var(new DynamicObject());
        result.getDynamicObject()->setProperty("master", settings[master]);
        result.getDynamicObject()->setProperty("peak", renderPeak(settings));
        return result;
    }
    if (mode == "match" || mode == "distance") {
        const auto mono = requestAudio(request);
        const double audioRate = request.getProperty("audioRate", 48000.0);
        auto result = var(new DynamicObject());
        auto* object = result.getDynamicObject();
        try {
            if (mode == "distance") {
                object->setProperty("distance", matchDistance(mono.data(), (int)mono.size(), audioRate, requestSettings(request),
                    (int)request.getProperty("note", 60), (double)request.getProperty("holdSeconds", -1.0)));
                return result;
            }
            MatchOptions options;
            options.evaluations = request.getProperty("evaluations", 2000);
            options.note = request.getProperty("note", -1);
            options.maxSeconds = request.getProperty("seconds", 3.0);
            options.threads = request.getProperty("threads", 0);
            options.seed = (uint32_t)(int)request.getProperty("seed", 1);
            MatchProgress progress;
            const auto begin = Time::getMillisecondCounterHiRes();
            const auto found = matchSound(mono.data(), (int)mono.size(), audioRate, options, &progress);
            object->setProperty("seconds", (Time::getMillisecondCounterHiRes() - begin) / 1000.0);
            object->setProperty("distance", found.distance);
            object->setProperty("startDistance", found.startDistance);
            object->setProperty("note", found.note);
            object->setProperty("cents", found.cents);
            object->setProperty("frequency", found.frequency);
            object->setProperty("holdSeconds", found.holdSeconds);
            object->setProperty("evaluations", found.evaluations);
            object->setProperty("startedFrom", String::fromUTF8(found.seed.c_str()));
            object->setProperty("progress", progress.progress.load());
            object->setProperty("parameters", settingsObject(found.settings));
        } catch (const std::invalid_argument& error) { throw std::runtime_error(std::string("Match rejected: ") + error.what()); }
        return result;
    }
    const double rate = request.getProperty("sampleRate", 48000.0);
    const int frames = request.getProperty("frames", 48000), block = request.getProperty("blockSize", 128);
    expect(rate >= 8000 && rate <= 192000 && frames > 0 && frames <= rate * 120 && block > 0 && block <= 8192, "Invalid synth fixture configuration");
    Settings settings = requestSettings(request);
    struct Event { int frame; String type; int note; float velocity, value; String id; int channel; };
    std::vector<Event> events;
    if (const auto* list = request["events"].getArray())
        for (const auto& item : *list) events.push_back({(int)item["frame"], item["type"].toString(), (int)item.getProperty("note", 60),
            (float)item.getProperty("velocity", 1.0), (float)item.getProperty("value", 0.0), item.getProperty("id", "").toString(),
            (int)item.getProperty("channel", 1)});
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    SynthEngine engine;
    engine.prepare(rate, block);
    if (request.hasProperty("fxOrder")) {
        StringArray ids;
        if (const auto* list = request["fxOrder"].getArray()) for (const auto& item : *list) ids.add(item.toString());
        FxOrder order{};
        expect(parseFxOrder(ids.joinIntoString(",").toStdString(), order), "Invalid fxOrder");
        engine.setFxOrder(order);
    }
    UserTables tables;
    Array<var> tableReports;
    std::shared_ptr<const Tuning> tuning;
    if (request.hasProperty("tuning")) {
        const auto spec = request["tuning"];
        const int root = spec.getProperty("rootNote", 60);
        const double frequency = spec.getProperty("rootFrequency", 261.6255653);
        try {
            tuning = spec.hasProperty("edo") ? Tuning::equal((int)spec["edo"], (double)spec.getProperty("period", 2.0), root, frequency)
                                             : Tuning::fromScala(spec["scala"].toString().toStdString(), root, frequency);
        } catch (const std::invalid_argument& error) { throw std::runtime_error(std::string("Tuning rejected: ") + error.what()); }
        engine.setTuning(tuning);
    }
    LfoCurves curves;
    if (const auto* list = request["lfoShapes"].getArray()) for (const auto& spec : *list) {
        const int index = spec.getProperty("lfo", 0);
        expect(isPositiveAndBelow(index, lfos), "LFO index must be 0..3");
        try { curves[(size_t)index] = buildCurve(spec); }
        catch (const std::invalid_argument& error) { throw std::runtime_error(std::string("Curve rejected: ") + error.what()); }
        engine.setLfoCurve(index, curves[(size_t)index]);
    }
    if (const auto* list = request["wavetables"].getArray()) for (const auto& spec : *list) {
        const int oscillator = spec.getProperty("oscillator", 0);
        expect(isPositiveAndBelow(oscillator, oscillators), "Wavetable oscillator must be 0..2");
        var report;
        try { tables[(size_t)oscillator] = buildTable(spec, report); }
        catch (const std::invalid_argument& error) { throw std::runtime_error(std::string("Wavetable rejected: ") + error.what()); }
        engine.setUserTable(oscillator, tables[(size_t)oscillator]);
        tableReports.add(report);
        if (spec.hasProperty("output")) {
            const auto encoded = tables[(size_t)oscillator]->encode();
            std::vector<float> frames(encoded.size());
            for (size_t i = 0; i < encoded.size(); ++i) frames[i] = encoded[i] / 32767.0f;
            expect(File(spec["output"].toString()).replaceWithData(frames.data(), frames.size() * sizeof(float)), "Could not write wavetable frames");
            // Round trip through the storage format must give the same table.
            const auto decoded = UserWavetable::decode(encoded.data(), encoded.size(), "copy")->encode();
            expect(decoded == encoded, "Wavetable storage round trip changed the table");
        }
    }
    SynthContext context;
    context.bpm = request.getProperty("bpm", 120.0);
    context.playing = request.getProperty("playing", false);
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
            if (at > rendered) {
                auto segment = context;
                segment.beat = (offset + rendered) / rate * context.bpm / 60.0;
                engine.render(left.data() + offset + rendered, right.data() + offset + rendered, at - rendered, settings, segment);
                rendered = at;
            }
            if (event.type == "on") engine.noteOn(event.note, event.velocity, settings, event.channel);
            else if (event.type == "off") engine.noteOff(event.note, settings, event.channel);
            else if (event.type == "bend") engine.pitchBend(event.value, event.channel);
            else if (event.type == "wheel") engine.modWheel(event.value);
            else if (event.type == "pressure") engine.aftertouch(event.value, event.channel);
            else if (event.type == "slide") engine.slide(event.value, event.channel);
            else if (event.type == "pedal") engine.sustainPedal(event.value >= .5f, settings);
            else if (event.type == "allOff") engine.allNotesOff();
            else if (event.type == "panic") engine.reset();
            else if (event.type == "set") {
                const auto index = parameterIndex(event.id.toStdString());
                expect(index >= 0, "Unknown synth parameter " + event.id);
                settings[(size_t)index] = event.value;
            }
        }
        if (rendered < count) {
            auto segment = context;
            segment.beat = (offset + rendered) / rate * context.bpm / 60.0;
            engine.render(left.data() + offset + rendered, right.data() + offset + rendered, count - rendered, settings, segment);
        }
        const auto elapsed = Time::getHighResolutionTicks() - begin;
        if (count == block) timings.push_back(elapsed * 1.0e6 / ticks);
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
    auto result = var(new DynamicObject());
    auto* object = result.getDynamicObject();
    if (request.hasProperty("output")) {
        const File destination(request["output"].toString());
        expect(destination.replaceWithData(interleaved.data(), interleaved.size() * sizeof(float)), "Could not write synth output");
        object->setProperty("output", destination.getFullPathName());
    }
    std::sort(timings.begin(), timings.end());
    object->setProperty("frames", frames);
    object->setProperty("wavetables", tableReports);
    object->setProperty("finite", finite);
    object->setProperty("peak", peakValue);
    object->setProperty("rms", std::sqrt(sumSquares / std::max(1, frames * 2)));
    object->setProperty("maxVoices", maxVoices);
    object->setProperty("blockMicrosMedian", timings.empty() ? 0.0 : timings[timings.size() / 2]);
    object->setProperty("blockMicrosMax", timings.empty() ? 0.0 : timings.back());
    object->setProperty("blockMicrosBudget", block / rate * 1.0e6);
    return result;
}
