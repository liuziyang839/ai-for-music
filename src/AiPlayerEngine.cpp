#include "AiPlayerEngine.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace afm::players {
namespace {
constexpr double epsilon = 1.e-8;
constexpr std::array<Style, 8> catalog{{
    {"pop", "流行", {0, 8, -1, -1}, {6, 10, 14, -1}, .55, .5, .95},
    {"rock", "摇滚", {0, 8, -1, -1}, {2, 6, 10, 14}, .7, .5, .95},
    {"rnb", "R&B", {0, 8, -1, -1}, {3, 7, 11, 14}, .55, .58, .95},
    {"lofi", "Lo-fi", {0, 8, -1, -1}, {7, 10, 15, -1}, .38, .6, .95},
    {"electronic", "电子", {0, 4, 8, 12}, {3, 7, 11, 15}, .8, .5, .95},
    {"jazz", "爵士", {0, 8, -1, -1}, {6, 10, 14, -1}, .5, 2. / 3., .95},
    {"funk", "Funk", {0, 8, -1, -1}, {3, 6, 10, 15}, .9, .54, .95},
    {"bossa", "Bossa", {0, 6, 8, 14}, {3, 10, 15, -1}, .55, .5, .95},
}};

uint32_t hash(uint32_t value) {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    return value ^ (value >> 16);
}
double random(const Parameters& p, const Bar& bar, int lane, int step, int purpose) {
    const auto origin = (uint64_t)std::llround((bar.gridOrigin >= 0 ? bar.gridOrigin : bar.start) * 960.);
    auto value = p.seed ^ hash((uint32_t)origin) ^ hash((uint32_t)(origin >> 32));
    value ^= hash((uint32_t)lane + 101) ^ hash((uint32_t)step + 131071) ^ hash((uint32_t)purpose + 524287);
    return (hash(value) + .5) / 4294967296.;
}
int pc(int pitch) { return (pitch % 12 + 12) % 12; }
bool contains(const std::vector<int>& tones, int pitch) {
    return std::find(tones.begin(), tones.end(), pc(pitch)) != tones.end();
}
const Chord& chordAt(const Bar& bar, double at) {
    for (const auto& chord : bar.chords)
        if (chord.start <= at + epsilon && chord.end > at + epsilon) return chord;
    throw std::invalid_argument("Player harmony must cover each generated onset");
}
int closestPitch(int pitchClass, int near, int low, int high) {
    int best = -1, distance = 1000;
    for (int pitch = low; pitch <= high; ++pitch) if (pc(pitch) == pc(pitchClass)) {
        const auto next = std::abs(pitch - near);
        if (next < distance) { best = pitch; distance = next; }
    }
    if (best < 0) throw std::invalid_argument("The player's register cannot contain the requested chord tone");
    return best;
}
std::vector<int> voice(const Parameters& p, const Chord& chord, const std::vector<int>& previous) {
    std::vector<int> tones{chord.root};
    // Three independently moving voices keep density separate from harmonic motion.
    for (const auto interval : {3, 4, 7, 10, 11, 2, 5, 6, 8, 9, 1}) {
        const auto tone = pc(chord.root + interval);
        if (contains(chord.pitchClasses, tone) && !contains(tones, tone)) tones.push_back(tone);
        if (tones.size() == 3) break;
    }
    const auto centre = (p.low + p.high) / 2;
    auto reference = previous.empty() ? std::vector<int>{centre - 4, centre, centre + 3} : previous;
    while (reference.size() < 3) reference.push_back(reference.back() + 4);
    std::vector<int> candidates;
    for (int pitch = p.low; pitch <= p.high; ++pitch) if (contains(tones, pitch)) candidates.push_back(pitch);
    double bestScore = std::numeric_limits<double>::max();
    std::vector<int> best;
    for (const int a : candidates) for (const int b : candidates) for (const int c : candidates) {
        if (b <= a || c <= b || c - a > 24) continue;
        if (tones.size() >= 3 && (pc(a) == pc(b) || pc(a) == pc(c) || pc(b) == pc(c))) continue;
        const auto score = std::abs(a - reference[0]) + std::abs(b - reference[1]) + std::abs(c - reference[2])
            + .02 * (c - a) + .001 * std::abs(a + b + c - centre * 3);
        if (score < bestScore) { bestScore = score; best = {a, b, c}; }
    }
    if (best.empty()) {
        for (const auto a : candidates) for (const auto c : candidates) if (a < c) {
            const auto score = std::abs(a - reference[0]) + std::abs(c - reference[1]);
            if (score < bestScore) { bestScore = score; best = {a, c}; }
        }
    }
    if (best.empty() && !candidates.empty()) best = {closestPitch(pc(candidates[0]), centre, p.low, p.high)};
    if (best.empty()) throw std::invalid_argument("The keyboard register contains no chord tones");
    return best;
}

struct Builder {
    const Parameters& p;
    const Bar& bar;
    Result result;

    double swung(double beat) const {
        const auto origin = bar.gridOrigin >= 0 ? bar.gridOrigin : bar.start;
        const auto step = (int)std::llround((beat - origin) * 4.);
        if (std::abs(origin + step * .25 - beat) < epsilon && step % 2 != 0)
            return beat + .25 * (2 * p.swing - 1);
        return beat;
    }
    void add(int pitch, double beat, double duration, int lane, int step, double accent = 0, bool fill = false,
             std::optional<double> exactTime = {}) {
        if (beat < bar.start - epsilon || beat >= bar.end - epsilon) return;
        double at = exactTime.value_or(swung(beat)), velocityOffset = 0;
        const auto& groove = bar.groove;
        if (!exactTime && !groove.cells.empty()) {
            const auto index = (long long)std::llround((beat - groove.origin) / groove.grid);
            const auto count = (long long)groove.cells.size();
            const auto& cell = groove.cells[(size_t)((index % count + count) % count)];
            if (cell.present) {
                const auto target = groove.origin + index * groove.grid + cell.offset;
                at += groove.amount * (target - at);
                velocityOffset = cell.velocityDelta * groove.amount;
            }
        }
        // A followed kick retains its exact onset. Other humanisation is bounded and repeatable.
        if (!exactTime) at += (2 * random(p, bar, lane, step, 1) - 1) * p.humanize * .018;
        at = std::clamp(at, bar.start, bar.end - 1. / 960.);
        const auto energy = std::clamp(p.energy + bar.energyLift, 0., 1.);
        const auto variation = 14 * random(p, bar, lane, step, 2) - 7;
        const auto velocity = std::clamp((int)std::lround(33 + energy * 73 + accent + variation + velocityOffset), 1, 127);
        const auto end = std::min({bar.end, beat + duration, at + duration});
        result.notes.push_back({pitch, velocity, at, std::max(1. / 960., end - at), beat, fill});
    }
};

bool isStep(const std::array<int, 4>& steps, int step) {
    return std::find(steps.begin(), steps.end(), step % 16) != steps.end();
}
void drums(Builder& b) {
    const auto& p = b.p;
    const auto& s = style(p.style);
    const auto origin = b.bar.gridOrigin >= 0 ? b.bar.gridOrigin : b.bar.start;
    const auto first = (int)std::ceil((b.bar.start - origin) * 4 - epsilon);
    const auto steps = (int)std::ceil((b.bar.end - origin) * 4 - epsilon);
    const auto fill = b.bar.sectionEnd && random(p, b.bar, toms, 0, 7) < p.fill;
    b.result.filled = fill && p.pieces[toms];
    for (int step = first; step < steps; ++step) {
        const auto at = origin + step * .25;
        const auto chance = random(p, b.bar, kick, step, 3);
        if (p.pieces[kick] && (isStep(s.kicks, step) || (isStep(s.extraKicks, step) && chance < p.complexity * s.density)))
            b.add(36, at, .18, kick, step, 6);
        // Fills use toms so the backbeat definition remains true at every complexity.
        if (step % 8 == 4) {
            if (p.pieces[snare]) b.add(38, at, .18, snare, step, 8);
            if (p.pieces[clap]) b.add(39, at, .16, clap, step, 5);
        }
        const auto hat = step % 4 == 0 || (step % 2 == 0 && p.complexity >= .2)
            || (step % 2 == 1 && random(p, b.bar, closedHat, step, 3) < p.complexity * s.density);
        if (p.pieces[closedHat] && hat) b.add(42, at, .11, closedHat, step, step % 4 == 0 ? -4 : -12);
        if (p.pieces[openHat] && step % 8 == 6 && random(p, b.bar, openHat, step, 3) < p.complexity * .65)
            b.add(46, at, .22, openHat, step, -9);
        if (p.pieces[percussion] && (step % 4 == 3 || (s.id == std::string("bossa") && step % 4 == 2))
            && random(p, b.bar, percussion, step, 3) < p.complexity * s.density)
            b.add(37, at, .12, percussion, step, -15);
        if (fill && p.pieces[toms] && at >= b.bar.end - 1. - epsilon
            && (step % 2 == 0 || random(p, b.bar, toms, step, 3) < p.complexity))
            b.add(std::array{45, 47, 50}[(size_t)(step % 3)], at, .16, toms, step, 2, true);
    }
    if (p.pieces[crash] && b.bar.energyLift > 0 && random(p, b.bar, crash, 0, 3) < p.complexity)
        b.add(49, origin + first * .25, .4, crash, first, 2);
}

void bass(Builder& b) {
    const auto& p = b.p;
    const auto& s = style(p.style);
    const auto filling = b.bar.sectionEnd && random(p, b.bar, 10, 0, 7) < p.fill;
    struct Pulse { double beat; bool kick; };
    std::vector<Pulse> pulses;
    if (p.followKick && !b.bar.kicks.empty()) {
        for (const auto at : b.bar.kicks) pulses.push_back({at, true});
    } else {
        const auto origin = b.bar.gridOrigin >= 0 ? b.bar.gridOrigin : b.bar.start;
        const auto first = (int)std::ceil((b.bar.start - origin) * 4 - epsilon);
        const auto steps = (int)std::ceil((b.bar.end - origin) * 4 - epsilon);
        for (int step = first; step < steps; ++step) {
            const auto core = isStep(s.kicks, step);
            const auto threshold = step % 4 == 0 ? .15 : step % 2 == 0 ? .45 : .7;
            const auto styled = isStep(s.extraKicks, step) && random(p, b.bar, 10, step, 6) < p.complexity * s.density;
            if (core || styled || p.complexity * (.6 + .5 * s.density) > threshold + random(p, b.bar, 10, step, 3) * (1 - threshold))
                pulses.push_back({origin + step * .25, false});
        }
        if (filling) for (double at = std::max(b.bar.start, b.bar.end - 1.); at < b.bar.end - epsilon; at += .25)
            if (std::none_of(pulses.begin(), pulses.end(), [&](const auto& pulse) { return std::abs(pulse.beat - at) < epsilon; })) pulses.push_back({at, false});
    }
    for (const auto& chord : b.bar.chords) {
        const auto at = std::max(b.bar.start, chord.start);
        if (at >= b.bar.end - epsilon) continue;
        if (std::none_of(pulses.begin(), pulses.end(), [&](const auto& pulse) { return std::abs(at - pulse.beat) < .035; }))
            pulses.push_back({at, false});
    }
    std::sort(pulses.begin(), pulses.end(), [](const auto& a, const auto& c) { return a.beat < c.beat; });
    auto previous = (p.low + p.high) / 2;
    for (size_t index = 0; index < pulses.size(); ++index) {
        const auto& pulse = pulses[index];
        const auto& chord = chordAt(b.bar, pulse.beat);
        const auto strong = std::abs(pulse.beat - std::round(pulse.beat)) < epsilon;
        auto tone = chord.bass;
        if (!strong && random(p, b.bar, 10, (int)index, 4) > .55)
            tone = chord.pitchClasses[(size_t)(random(p, b.bar, 10, (int)index, 5) * chord.pitchClasses.size())];
        const auto pitch = closestPitch(tone, previous, p.low, p.high);
        const auto end = index + 1 < pulses.size() ? pulses[index + 1].beat : b.bar.end;
        const auto duration = std::max(.04, std::min(end, chord.end) - pulse.beat) * .82;
        b.add(pitch, pulse.beat, duration, 10, (int)index, (strong ? 4 : -3) + 6 * (s.density - .55), filling && pulse.beat >= b.bar.end - 1.,
              pulse.kick ? std::optional(pulse.beat) : std::nullopt);
        previous = pitch;
    }
}

void keyboard(Builder& b, const std::vector<int>& previousVoicing) {
    auto previous = previousVoicing;
    const auto accent = -12 + 8 * style(b.p.style).density;
    int event = 0;
    for (const auto& chord : b.bar.chords) {
        const auto first = std::max(chord.start, b.bar.start), last = std::min(chord.end, b.bar.end);
        if (last <= first + epsilon) continue;
        auto pitches = voice(b.p, chord, previous);
        previous = pitches;
        const auto texture = b.p.texture;
        const auto step = texture == Texture::arpeggio ? (b.p.complexity >= .55 ? .25 : .5)
            : texture == Texture::syncopated ? .5 : b.p.complexity >= .7 ? 1. : 2.;
        for (double pulse = first; pulse < last - epsilon; pulse += step, ++event) {
            const auto syncStyle = b.p.style == "funk" || b.p.style == "rnb" || b.p.style == "bossa";
            const auto at = pulse + (syncStyle && texture == Texture::block && pulse > first + epsilon ? .5 : 0.);
            if (at >= last - epsilon) continue;
            const auto gate = b.p.style == "lofi" ? .96 : b.p.style == "electronic" || b.p.style == "funk" ? .6
                : texture == Texture::block ? .92 : .72;
            const auto duration = std::min(last - at, step * gate);
            if (texture == Texture::arpeggio) {
                const auto order = (size_t)((event + b.p.seed % pitches.size()) % pitches.size());
                const auto selected = b.p.style == "jazz" || b.p.style == "rnb" ? pitches.size() - 1 - order : order;
                b.add(pitches[selected], at, duration, 20, event, accent + 2);
            } else {
                const auto sync = texture == Texture::syncopated && at > first + epsilon && event % 2 == 0;
                if (sync && random(b.p, b.bar, 20, event, 3) > b.p.complexity) continue;
                for (size_t v = 0; v < pitches.size(); ++v) b.add(pitches[v], at, duration, 20 + (int)v, event, accent);
            }
        }
    }
    if (b.bar.sectionEnd && random(b.p, b.bar, 20, 0, 7) < b.p.fill) {
        b.result.filled = true;
        for (int step = 0; step < 2; ++step) {
            const auto at = b.bar.end - .5 + step * .25;
            if (at < b.bar.start) continue;
            const auto& chord = chordAt(b.bar, at);
            const auto pitches = voice(b.p, chord, previous);
            const auto pitch = pitches[(size_t)((step + b.p.seed) % pitches.size())];
            if (std::none_of(b.result.notes.begin(), b.result.notes.end(), [&](const auto& note) { return note.pitch == pitch && std::abs(note.gridBeat - at) < epsilon; }))
                b.add(pitch, at, std::min(.18, chord.end - at), 24, step, accent + 3, true);
        }
    }
    b.result.lastVoicing = previous;
}
}

const std::array<Style, 8>& styles() { return catalog; }
const Style& style(const std::string& id) {
    for (const auto& item : catalog) if (id == item.id) return item;
    throw std::invalid_argument("Unknown player style");
}
void validate(const Parameters& p) {
    style(p.style);
    for (const auto value : {p.complexity, p.energy, p.fill, p.humanize})
        if (!std::isfinite(value) || value < 0 || value > 1) throw std::invalid_argument("Player amounts must be between 0 and 1");
    if (!std::isfinite(p.swing) || p.swing < .5 || p.swing > .75) throw std::invalid_argument("Player swing must be between 0.5 and 0.75");
    if (p.low < 0 || p.high > 127 || p.high < p.low)
        throw std::invalid_argument("Player register must stay in MIDI range with low no higher than high");
}
Result generateBar(const Parameters& p, const Bar& bar, const std::vector<int>& previousVoicing) {
    validate(p);
    if (!std::isfinite(bar.start) || !std::isfinite(bar.end) || bar.start < 0 || bar.end <= bar.start || bar.end - bar.start > 128)
        throw std::invalid_argument("Invalid player bar bounds");
    if (p.kind != Kind::drummer && bar.chords.empty()) throw std::invalid_argument("Player harmony is empty");
    for (const auto& chord : bar.chords) if (chord.pitchClasses.empty() || chord.end <= chord.start)
        throw std::invalid_argument("Invalid player chord");
    if (!bar.groove.cells.empty() && (!std::isfinite(bar.groove.grid) || bar.groove.grid <= 0))
        throw std::invalid_argument("Invalid player groove grid");
    Builder builder{p, bar, {}};
    if (p.kind == Kind::drummer) drums(builder);
    else if (p.kind == Kind::bass) bass(builder);
    else keyboard(builder, previousVoicing);
    auto& notes = builder.result.notes;
    std::stable_sort(notes.begin(), notes.end(), [](const auto& a, const auto& b) {
        return std::tie(a.start, a.pitch) < std::tie(b.start, b.pitch);
    });
    return std::move(builder.result);
}
std::vector<Note> generate(const Parameters& p, const std::vector<Bar>& bars) {
    std::vector<Note> notes;
    std::vector<int> previous;
    for (const auto& bar : bars) {
        auto result = generateBar(p, bar, previous);
        previous = std::move(result.lastVoicing);
        notes.insert(notes.end(), result.notes.begin(), result.notes.end());
        if (notes.size() > 10000) throw std::invalid_argument("Player clip exceeds 10000 notes");
    }
    return notes;
}
}
