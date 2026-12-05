// Offline fixture for afm_multisample: loads instruments and renders the exact engine the host runs.
//   {"type": "afm_multisample", "mode": "render" | "info" | "specs" | "presets" | "convert", ...}
// info:    path, preset, preloadFrames, stream -> instrument summary and every region.
// render:  path, preset, preloadFrames, stream, offline (wait for disk), realtime (pace blocks to the clock),
//          sampleRate, blockSize, frames, preset (factory sound name), parameters {id: value},
//          events [{frame, type: on|off|cc|bend|allOff|panic|set, note, velocity, number, value, id}],
//          output (interleaved float32 stereo file).
// convert: input, output (.flac/.wav), bits -> re-encodes audio with JUCE (FLAC streaming tests).
#include "../src/MultisampleDSP.h"
#include <stdexcept>
#include <thread>

using namespace juce;
using namespace afm::multisample;
namespace {
void expect(bool valid, const String& reason) { if (!valid) throw std::runtime_error(reason.toStdString()); }
var obj() { return var(new DynamicObject()); }
void put(var& o, const char* key, const var& value) { o.getDynamicObject()->setProperty(key, value); }

var summary(const Instrument& instrument, bool regions) {
    auto result = obj();
    put(result, "name", instrument.name); put(result, "format", instrument.format);
    put(result, "regionCount", (int)instrument.regions.size()); put(result, "sampleCount", (int)instrument.samples.size());
    put(result, "streamedSamples", instrument.streamedSamples); put(result, "missingSamples", instrument.missingSamples);
    put(result, "residentBytes", (int64)instrument.residentBytes); put(result, "preset", instrument.preset);
    put(result, "noteOffset", instrument.noteOffset);
    put(result, "keyswitch", Array<var>{instrument.keyswitchLow, instrument.keyswitchHigh, instrument.keyswitchDefault});
    Array<var> problems, presets, unsupported, cc, labels;
    for (const auto& p : instrument.problems) problems.add(p);
    for (const auto& p : instrument.presets) presets.add(Array<var>{p.name, p.bank, p.program});
    for (const auto& [name, count] : instrument.unsupported) unsupported.add(Array<var>{name, count});
    for (const auto value : instrument.initialCc) cc.add(value);
    for (const auto& [key, label] : instrument.keyswitchLabels) labels.add(Array<var>{key, label});
    put(result, "problems", problems); put(result, "presets", presets); put(result, "unsupported", unsupported);
    put(result, "initialCc", cc); put(result, "keyswitchLabels", labels);
    if (regions) {
        Array<var> rows;
        static const char* triggers[]{"attack", "release", "first", "legato", "release_key"};
        static const char* loops[]{"unset", "no_loop", "one_shot", "loop_continuous", "loop_sustain"};
        for (const auto& r : instrument.regions) {
            auto row = obj();
            const auto& sample = *instrument.samples[(size_t)r.sample];
            put(row, "sample", sample.path.isEmpty() ? String(r.sample) : File(sample.path).getFileName());
            put(row, "keys", Array<var>{r.loKey, r.hiKey}); put(row, "velocities", Array<var>{r.loVel, r.hiVel});
            put(row, "keycenter", r.keycenter); put(row, "keytrack", r.keytrack); put(row, "tune", r.tune); put(row, "transpose", r.transpose);
            put(row, "volume", r.volume); put(row, "amplitude", r.amplitude); put(row, "pan", r.pan); put(row, "veltrack", r.ampVeltrack);
            put(row, "trigger", triggers[(int)r.trigger]); put(row, "rtDecay", r.rtDecay);
            put(row, "loop", loops[(int)r.loopMode]); put(row, "loopPoints", Array<var>{(int64)r.loopStart, (int64)r.loopEnd});
            put(row, "offset", (int64)r.offset); put(row, "end", (int64)r.end);
            put(row, "seq", Array<var>{r.seqLength, r.seqPosition}); put(row, "rand", Array<var>{r.loRand, r.hiRand});
            put(row, "group", (int64)r.group); put(row, "offBy", r.hasOffBy ? var((int64)r.offBy) : var());
            put(row, "amp", Array<var>{r.amp.delay, r.amp.attack, r.amp.hold, r.amp.decay, r.amp.sustain, r.amp.release});
            put(row, "filter", (int)r.filter); put(row, "cutoff", r.cutoff); put(row, "resonance", r.resonance);
            put(row, "fileg", Array<var>{r.filterEnvelope.attack, r.filterEnvelope.decay, r.filterEnvelope.sustain, r.filterEnvelope.release, r.filterEnvelopeDepth});
            put(row, "pitcheg", Array<var>{r.pitchEnvelope.delay, r.pitchEnvelope.attack, r.pitchEnvelope.hold, r.pitchEnvelope.decay,
                r.pitchEnvelope.sustain, r.pitchEnvelope.release, r.pitchEnvelopeDepth, r.pitchEnvelope.linear});
            put(row, "filegLinear", r.filterEnvelope.linear);
            Array<var> lfos;
            for (const auto& o : r.lfos) lfos.add(Array<var>{o.delay, o.fade, o.freq, o.volume, o.pitch, o.cutoff});
            put(row, "lfos", lfos);
            put(row, "swLast", r.swLast); put(row, "polyphony", Array<var>{r.polyphony, r.notePolyphony});
            put(row, "sampleRate", sample.rate); put(row, "channels", sample.channels); put(row, "frames", (int64)sample.frames);
            put(row, "streamed", sample.streamed());
            Array<var> conditions, triggersCc, mods;
            for (const auto& c : r.conditions) conditions.add(Array<var>{c.cc, c.low, c.high});
            for (const auto& c : r.ccTriggers) triggersCc.add(Array<var>{c.cc, c.low, c.high});
            for (const auto& m : r.modulations) mods.add(Array<var>{(int)m.target, m.cc, m.amount, m.curve});
            put(row, "conditions", conditions); put(row, "ccTriggers", triggersCc); put(row, "modulations", mods);
            rows.add(row);
        }
        put(result, "regions", rows);
    }
    return result;
}

std::shared_ptr<Instrument> load(const var& request) {
    LoadOptions options;
    options.preset = request.getProperty("program", 0);
    options.preloadFrames = (int64)request.getProperty("preloadFrames", (int64)defaultPreloadFrames);
    options.stream = request.getProperty("stream", true);
    return loadInstrument(File(request["path"].toString()), options);
}
}

juce::var runMultisampleFixture(const juce::var& request) {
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
        auto result = obj();
        put(result, "parameterCount", (int)parameterCount); put(result, "specs", rows);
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
    if (mode == "convert") {
        AudioFormatManager formats;
        formats.registerBasicFormats();
        const File input(request["input"].toString()), output(request["output"].toString());
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(input));
        expect(reader != nullptr, "Cannot read " + input.getFullPathName());
        auto* format = formats.findFormatForFileExtension(output.getFileExtension());
        expect(format != nullptr, "No writer for " + output.getFileExtension());
        output.deleteFile();
        std::unique_ptr<OutputStream> stream(new FileOutputStream(output));
        auto options = AudioFormatWriterOptions{}.withSampleRate(reader->sampleRate).withNumChannels((int)reader->numChannels)
            .withBitsPerSample((int)request.getProperty("bits", 24));
        auto writer = format->createWriterFor(stream, options);
        expect(writer != nullptr, "Cannot create writer");
        expect(writer->writeFromAudioReader(*reader, 0, reader->lengthInSamples), "Write failed");
        writer.reset();
        auto result = obj();
        put(result, "frames", (int64)reader->lengthInSamples);
        return result;
    }
    const auto instrument = load(request);
    if (mode == "info") return summary(*instrument, true);

    const double rate = request.getProperty("sampleRate", 48000.0);
    const int frames = request.getProperty("frames", 48000), block = request.getProperty("blockSize", 128);
    expect(rate >= 8000 && rate <= 192000 && frames > 0 && frames <= rate * 300 && block > 0 && block <= 8192, "Invalid fixture configuration");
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
            expect(index >= 0, "Unknown multisample parameter " + field.name.toString());
            const auto& spec = parameterSpecs()[(size_t)index];
            const auto value = (float)field.value;
            expect(std::isfinite(value) && value >= spec.minimum && value <= spec.maximum, "Parameter out of range: " + field.name.toString());
            settings[(size_t)index] = value;
        }
    struct Event { int frame; String type; int note, number; float velocity, value; String id; };
    std::vector<Event> events;
    if (const auto* list = request["events"].getArray())
        for (const auto& item : *list) events.push_back({(int)item["frame"], item["type"].toString(), (int)item.getProperty("note", 60),
            (int)item.getProperty("number", 64), (float)item.getProperty("velocity", 1.0), (float)item.getProperty("value", 0.0),
            item.getProperty("id", "").toString()});
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    MultisampleEngine engine;
    engine.prepare(rate, block);
    engine.setInstrument(instrument);
    const bool realtime = request.getProperty("realtime", false);
    engine.setOffline(request.getProperty("offline", !realtime));
    std::vector<float> left((size_t)frames), right((size_t)frames), interleaved((size_t)frames * 2);
    std::vector<double> timings;
    int maxVoices = 0;
    size_t next = 0;
    const auto ticks = Time::getHighResolutionTicksPerSecond();
    const auto clockStart = Time::getHighResolutionTicks();
    for (int offset = 0; offset < frames; offset += block) {
        const auto count = std::min(block, frames - offset);
        if (realtime) {  // emulate an audio device: block n may start no earlier than n * blockSize / rate
            const auto due = clockStart + (int64)((double)offset / rate * (double)ticks);
            while (Time::getHighResolutionTicks() < due) std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        const auto begin = Time::getHighResolutionTicks();
        int rendered = 0;
        while (next < events.size() && events[next].frame < offset + count) {
            const auto& event = events[next++];
            const auto at = jlimit(0, count, event.frame - offset);
            if (at > rendered) {
                engine.render(left.data() + offset + rendered, right.data() + offset + rendered, at - rendered, settings);
                rendered = at;
            }
            if (event.type == "on") engine.noteOn(event.note, event.velocity, settings);
            else if (event.type == "off") engine.noteOff(event.note, settings);
            else if (event.type == "cc") engine.controller(event.number, event.value, settings);
            else if (event.type == "bend") engine.pitchBend(event.value);
            else if (event.type == "allOff") engine.allNotesOff();
            else if (event.type == "panic") engine.reset();
            else if (event.type == "set") {
                const auto index = parameterIndex(event.id.toStdString());
                expect(index >= 0, "Unknown multisample parameter " + event.id);
                settings[(size_t)index] = event.value;
            }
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
    put(result, "frames", frames); put(result, "finite", finite); put(result, "peak", peakValue);
    put(result, "rms", std::sqrt(sumSquares / std::max(1, frames * 2))); put(result, "maxVoices", maxVoices);
    put(result, "activeVoicesAtEnd", engine.activeVoices()); put(result, "underruns", (int64)engine.underruns());
    put(result, "blockMicrosMedian", timings.empty() ? 0.0 : timings[timings.size() / 2]);
    put(result, "blockMicrosP99", timings.empty() ? 0.0 : timings[std::min(timings.size() - 1, timings.size() * 99 / 100)]);
    put(result, "blockMicrosMax", timings.empty() ? 0.0 : timings.back());
    put(result, "blockMicrosBudget", block / rate * 1.0e6);
    put(result, "instrument", summary(*instrument, false));
    engine.setInstrument(nullptr);
    return result;
}
