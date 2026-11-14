#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace afm::players {
enum class Kind { drummer, bass, keyboard };
enum class Texture { block, arpeggio, syncopated };
enum DrumPiece { kick, snare, closedHat, openHat, toms, crash, percussion, clap, pieceCount };

struct Style {
    const char* id;
    const char* name;
    std::array<int, 4> kicks;
    std::array<int, 4> extraKicks;
    double density;
    double suggestedSwing;
    double backbeatMinimum;
};
const std::array<Style, 8>& styles();
const Style& style(const std::string& id);

struct Parameters {
    Kind kind = Kind::drummer;
    std::string style = "pop";
    double complexity = .5, energy = .5, fill = .5, swing = .5, humanize = .12;
    uint32_t seed = 1;
    std::array<bool, pieceCount> pieces{true, true, true, true, true, true, true, false};
    int low = 36, high = 60;
    bool followKick = false;
    Texture texture = Texture::block;
    bool operator==(const Parameters&) const = default;
};

struct Chord {
    double start = 0, end = 4;
    int root = 0, bass = 0;
    std::vector<int> pitchClasses{0, 4, 7};
    bool operator==(const Chord&) const = default;
};
struct GrooveCell {
    double offset = 0, velocityDelta = 0;
    bool present = false;
    bool operator==(const GrooveCell&) const = default;
};
struct Groove {
    double grid = .25, origin = 0, amount = 1;
    std::vector<GrooveCell> cells;
    bool operator==(const Groove&) const = default;
};
struct Bar {
    double start = 0, end = 4;
    double gridOrigin = -1;
    double energyLift = 0;
    bool sectionEnd = false;
    std::vector<Chord> chords;
    std::vector<double> kicks;
    Groove groove;
    bool operator==(const Bar&) const = default;
};
struct Note {
    int pitch = 60, velocity = 90;
    double start = 0, length = .25, gridBeat = 0;
    bool fill = false;
    bool operator==(const Note&) const = default;
};
struct Result {
    std::vector<Note> notes;
    std::vector<int> lastVoicing;
    bool filled = false;
};

void validate(const Parameters&);
Result generateBar(const Parameters&, const Bar&, const std::vector<int>& previousVoicing = {});
std::vector<Note> generate(const Parameters&, const std::vector<Bar>&);
}
