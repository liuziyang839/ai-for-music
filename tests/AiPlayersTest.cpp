#include "../src/AiPlayerEngine.h"
#include <juce_core/juce_core.h>
#include <chrono>
#include <future>
#include <iostream>

using namespace juce;
using namespace afm::players;
namespace {
var object(std::initializer_list<std::pair<Identifier, var>> fields) {
    auto* result = new DynamicObject();
    for (const auto& [key, value] : fields) result->setProperty(key, value);
    return result;
}
Parameters parameters(const var& value) {
    Parameters p;
    const auto kind = value["kind"].toString();
    p.kind = kind == "bass" ? Kind::bass : kind == "keyboard" ? Kind::keyboard : Kind::drummer;
    if (p.kind == Kind::keyboard) { p.low = 48; p.high = 84; }
    if (value.hasProperty("style")) p.style = value["style"].toString().toStdString();
    if (value.hasProperty("complexity")) p.complexity = value["complexity"];
    if (value.hasProperty("energy")) p.energy = value["energy"];
    if (value.hasProperty("fill")) p.fill = value["fill"];
    if (value.hasProperty("swing")) p.swing = value["swing"];
    if (value.hasProperty("humanize")) p.humanize = value["humanize"];
    if (value.hasProperty("seed")) p.seed = (uint32_t)(int64)value["seed"];
    if (value.hasProperty("low")) p.low = value["low"];
    if (value.hasProperty("high")) p.high = value["high"];
    if (value.hasProperty("followKick")) p.followKick = value["followKick"];
    if (const auto* pieces = value["pieces"].getArray())
        for (int i = 0; i < std::min((int)pieceCount, pieces->size()); ++i) p.pieces[(size_t)i] = (bool)(*pieces)[i];
    const auto texture = value["texture"].toString();
    p.texture = texture == "arpeggio" ? Texture::arpeggio : texture == "syncopated" ? Texture::syncopated : Texture::block;
    return p;
}
std::vector<Bar> bars(const var& value) {
    std::vector<Bar> result;
    const auto count = (int)value.getProperty("bars", 8);
    const auto length = (double)value.getProperty("barLength", 4.);
    const auto start = (double)value.getProperty("startBeat", 0.);
    for (int i = 0; i < count; ++i) {
        Bar bar;
        bar.start = start + i * length;
        bar.end = bar.start + length;
        bar.gridOrigin = value.getProperty("gridOrigin", -1.);
        bar.sectionEnd = (i + 1) % 4 == 0;
        if (value.hasProperty("sectionEnd")) bar.sectionEnd = value["sectionEnd"];
        bar.energyLift = value.getProperty("energyLift", 0.);
        if (const auto* chords = value["chords"].getArray()) {
            for (const auto& item : *chords) {
                Chord chord;
                chord.start = item["startBeat"]; chord.end = item["endBeat"];
                chord.root = item["root"]; chord.bass = item.getProperty("bass", chord.root);
                chord.pitchClasses.clear();
                for (const auto& tone : *item["pitchClasses"].getArray()) chord.pitchClasses.push_back((int)tone);
                if (chord.start < bar.end && chord.end > bar.start) bar.chords.push_back(chord);
            }
        } else {
            const auto root = std::array{0, 9, 5, 7}[(size_t)(i % 4)];
            bar.chords.push_back({bar.start, bar.end, root, root, {root, (root + (i % 4 == 1 ? 3 : 4)) % 12, (root + 7) % 12}});
        }
        if (const auto* kicks = value["kicks"].getArray())
            for (const auto& at : *kicks) if ((double)at >= bar.start && (double)at < bar.end) bar.kicks.push_back((double)at);
        if (const auto* cells = value["groove"].getArray()) {
            bar.groove.grid = value.getProperty("grooveGrid", .25);
            for (const auto& cell : *cells) bar.groove.cells.push_back({(double)cell, 0, true});
        }
        result.push_back(bar);
    }
    return result;
}
var run(const var& request) {
    const auto p = parameters(request);
    const auto input = bars(request);
    const auto iterations = (int)request.getProperty("iterations", 1);
    if (iterations < 1 || iterations > 1000) throw std::invalid_argument("Invalid iteration count");
    auto worker = std::async(std::launch::async, [=] {
        const auto start = std::chrono::steady_clock::now();
        std::vector<Note> notes;
        for (int i = 0; i < iterations; ++i) notes = generate(p, input);
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / iterations;
        return std::pair{notes, elapsed};
    });
    const auto [notes, elapsed] = worker.get();
    Array<var> events;
    for (const auto& note : notes) events.add(object({{"pitch", note.pitch}, {"velocity", note.velocity},
        {"startBeat", note.start}, {"lengthBeats", note.length}, {"gridBeat", note.gridBeat}, {"fill", note.fill}}));
    return object({{"ok", true}, {"notes", events}, {"milliseconds", elapsed}, {"workerThread", true}});
}
}
int main() {
    std::string line;
    while (std::getline(std::cin, line)) {
        var response;
        try { response = run(JSON::parse(String::fromUTF8(line.c_str()))); }
        catch (const std::exception& error) { response = object({{"ok", false}, {"error", String(error.what())}}); }
        std::cout << JSON::toString(response, true).toStdString() << std::endl;
    }
}
