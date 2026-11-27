#include "SongAnalysisDSP.h"
#include "SmartTempoDSP.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace afm::analysis {
namespace {
constexpr int fftOrder = 13, fftSize = 1 << fftOrder, hop = 2048;
using Spectrum = std::array<double, 12>;
struct Frame {
    Spectrum chroma{}, bass{};
    bool pitched = false;
};
struct Shape {
    const char* quality;
    std::initializer_list<int> intervals;
};
const Shape shapes[] = {
    {"major", {0, 4, 7}}, {"minor", {0, 3, 7}}, {"diminished", {0, 3, 6}}, {"augmented", {0, 4, 8}},
    {"sus2", {0, 2, 7}}, {"sus4", {0, 5, 7}}, {"power", {0, 7}}, {"sixth", {0, 4, 7, 9}},
    {"minor6", {0, 3, 7, 9}}, {"dominant7", {0, 4, 7, 10}}, {"major7", {0, 4, 7, 11}},
    {"minor7", {0, 3, 7, 10}}, {"half_diminished7", {0, 3, 6, 10}},
    {"diminished7", {0, 3, 6, 9}}, {"minor_major7", {0, 3, 7, 11}}, {"add9", {0, 2, 4, 7}},
    {"dominant9", {0, 2, 4, 7, 10}}, {"major9", {0, 2, 4, 7, 11}}, {"minor9", {0, 2, 3, 7, 10}}
};
constexpr int noChord = static_cast<int>(std::size(shapes)) * 12;
using Scores = std::array<double, noChord + 1>;

std::vector<Frame> frames(const Audio& audio, double tuning, const Progress& progress) {
    juce::dsp::FFT fft(fftOrder);
    std::array<float, fftSize> window{};
    for (int j = 0; j < fftSize; ++j)
        window[j] = .5f - .5f * std::cos(juce::MathConstants<float>::twoPi * j / fftSize);
    std::vector<float> bins(2 * fftSize);
    std::vector<Frame> result;
    for (int at = 0; at < static_cast<int>(audio.samples.size()); at += hop) {
        if (at % (32 * hop) == 0) progress(.60 + .22 * at / audio.samples.size(), "Extracting chord chroma");
        std::fill(bins.begin(), bins.end(), 0.f);
        for (int j = 0; j < fftSize; ++j) {
            const int index = at + j - fftSize / 2;
            if (index >= 0 && index < static_cast<int>(audio.samples.size())) bins[j] = window[j] * audio.samples[index];
        }
        fft.performFrequencyOnlyForwardTransform(bins.data(), true);
        Frame frame;
        const int lo = static_cast<int>(std::ceil(44 * fftSize / audio.rate));
        const int hi = static_cast<int>(std::min(fftSize / 2 - 1., 1600 * fftSize / audio.rate));
        const double peak = *std::max_element(bins.begin() + lo, bins.begin() + hi);
        if (peak > .02) for (int k = lo; k < hi; ++k) {
            if (bins[k] < .04 * peak || bins[k] <= bins[k - 1] || bins[k] < bins[k + 1]) continue;
            const double l = std::log(std::max(1e-12f, bins[k - 1]));
            const double c = std::log(bins[k]);
            const double r = std::log(std::max(1e-12f, bins[k + 1]));
            const double delta = std::clamp(.5 * (l - r) / (l - 2 * c + r), -.5, .5);
            const double hz = (k + delta) * audio.rate / fftSize;
            const double note = 69 + 12 * std::log2(hz / 440) - tuning;
            const auto rounded = std::lround(note);
            const double weight = std::pow(bins[k] / peak, .72) * std::max(0., 1. - 1.7 * std::abs(note - rounded));
            const int pitch = (rounded % 12 + 12) % 12;
            frame.chroma[pitch] += weight / std::sqrt(std::max(1., hz / 240));
            if (hz < 330) frame.bass[pitch] += weight * std::pow(100 / hz, 1.6);
        }
        const auto maximum = *std::max_element(frame.chroma.begin(), frame.chroma.end());
        frame.pitched = maximum > .1;
        if (frame.pitched) for (auto& value : frame.chroma) value /= maximum;
        const auto bassMaximum = *std::max_element(frame.bass.begin(), frame.bass.end());
        if (bassMaximum > 0) for (auto& value : frame.bass) value /= bassMaximum;
        result.push_back(frame);
    }
    return result;
}

Scores score(const Frame& frame) {
    Scores scores;
    scores.fill(-3.);
    scores[noChord] = frame.pitched ? -.4 : 0.;
    if (!frame.pitched) return scores;
    const double sum = std::accumulate(frame.chroma.begin(), frame.chroma.end(), 0.);
    for (int i = 0; i < noChord; ++i) {
        const auto& shape = shapes[i / 12];
        const int root = i % 12;
        double present = 0, missing = 0;
        for (int interval : shape.intervals) {
            const double strength = frame.chroma[(root + interval) % 12];
            present += strength;
            missing += std::max(0., .50 - strength);
        }
        scores[i] = .26 * present - .47 * (sum - present) - 1.5 * missing
            + .43 * frame.bass[root] + .12 * frame.chroma[root]
            - .30 * std::abs(static_cast<int>(shape.intervals.size()) - 3);
    }
    return scores;
}

juce::Array<var> chords(const Audio& audio, double first, double tuning, const Progress& progress) {
    const auto input = frames(audio, tuning, progress);
    const double frameSeconds = hop / audio.rate;
    std::vector<Scores> emissions;
    std::vector<std::array<int, noChord + 1>> back;
    Scores previous{};
    for (const auto& frame : input) {
        auto& current = emissions.emplace_back(score(frame));
        auto& predecessors = back.emplace_back();
        const auto best = static_cast<int>(std::max_element(previous.begin(), previous.end()) - previous.begin());
        Scores next;
        for (int chord = 0; chord <= noChord; ++chord) {
            const bool keep = previous[chord] >= previous[best] - 2.15;
            predecessors[chord] = keep ? chord : best;
            next[chord] = current[chord] + (keep ? previous[chord] : previous[best] - 2.15);
        }
        previous = next;
    }
    int label = static_cast<int>(std::max_element(previous.begin(), previous.end()) - previous.begin());
    std::vector<int> path(input.size());
    for (size_t i = path.size(); i-- > 0;) {
        path[i] = label;
        label = back[i][label];
    }
    juce::Array<var> result;
    const auto boundary = [&](size_t index) {
        return first + (index == path.size() ? audio.seconds() : std::max(0., (index - .5) * frameSeconds));
    };
    for (size_t start = 0; start < path.size();) {
        size_t end = start + 1;
        while (end < path.size() && path[end] == path[start]) ++end;
        if (path[start] != noChord) {
            Scores average{};
            Spectrum bass{};
            for (size_t i = start; i < end; ++i) {
                for (int j = 0; j < noChord; ++j) average[j] += emissions[i][j] / (end - start);
                for (int j = 0; j < 12; ++j) bass[j] += input[i].bass[j] / (end - start);
            }
            const int low = static_cast<int>(std::max_element(bass.begin(), bass.end()) - bass.begin());
            const auto peak = *std::max_element(average.begin(), average.begin() + noChord);
            double total = 0;
            for (int j = 0; j < noChord; ++j) total += std::exp(6 * (average[j] - peak));
            const auto candidate = [&](int id) {
                const int root = id % 12;
                return record({{"root", root}, {"quality", shapes[id / 12].quality},
                    {"bass", bass[low] > .35 && low != root && bass[low] > 1.25 * bass[root] ? var(low) : var()},
                    {"confidence", std::exp(6 * (average[id] - peak)) / total}});
            };
            auto row = candidate(path[start]);
            juce::Array<var> alternatives;
            average[path[start]] = -100;
            for (int j = 0; j < 3; ++j) {
                const int next = static_cast<int>(std::max_element(average.begin(), average.begin() + noChord) - average.begin());
                alternatives.add(candidate(next));
                average[next] = -100;
            }
            auto* fields = row.getDynamicObject();
            fields->setProperty("start", boundary(start));
            fields->setProperty("end", boundary(end));
            fields->setProperty("alternatives", alternatives);
            result.add(row);
        }
        start = end;
    }
    return result;
}

var keyFromChords(const juce::Array<var>& rows) {
    double best = -1, second = -1;
    int bestRoot = 0;
    bool bestMinor = false;
    double duration = 0;
    for (const auto& row : rows) duration += (double)row["end"] - (double)row["start"];
    if (duration <= 0) return {};
    for (bool minor : {false, true}) for (int root = 0; root < 12; ++root) {
        double support = 0;
        for (const auto& row : rows) {
            const int degree = ((int)row["root"] - root + 12) % 12;
            const auto quality = row["quality"].toString();
            const bool minorChord = quality.startsWith("minor");
            const double weight = degree == 0 && minor == minorChord ? 1. :
                degree == 5 || degree == 7 ? .50 : degree == (minor ? 3 : 4) || degree == (minor ? 8 : 9) ? .30 : 0.;
            support += weight * ((double)row["end"] - (double)row["start"]) / duration;
        }
        if (support > best) { second = best; best = support; bestRoot = root; bestMinor = minor; }
        else second = std::max(second, support);
    }
    return record({{"root", bestRoot}, {"scale", bestMinor ? "minor" : "major"}, {"confidence", best - second}});
}
}

var song(const Audio& rhythm, const Audio& pitched, const Audio& nativeChordAudio, double first,
         int numerator, int denominator, const File& application, const String& beatModel,
         const String& chordModel, const Progress& progress) {
    var detected, detectedKey;
    const Progress beatProgress = [&](double p, const String& message) { progress(.14 + .30 * p, message); };
    if (beatModel == "beat-this-small0") {
        detected = beatThisCurve(pitched, application, numerator, denominator, beatProgress);
        numerator = detected["beatsPerBar"];
    } else {
        try {
            detected = tempoCurve(rhythm, numerator, 4. / denominator, beatProgress, true);
        } catch (const std::runtime_error&) {
            progress(.44, "No reliable beat path");
        }
    }
    try {
        detectedKey = key(pitched, [&](double p, const String& message) { progress(.46 + .14 * p, message); });
    } catch (const std::runtime_error&) {
        progress(.60, "No reliable key");
    }
    const auto rows = chordModel == "chordino" ? chordinoChords(nativeChordAudio, first, progress)
        : chords(pitched, first, (double)detectedKey["tuningSemitones"], progress);
    var songKey;
    if (detectedKey.isObject()) {
        const auto primary = detectedKey["candidates"][0];
        songKey = record({{"root", primary["root"]}, {"scale", primary["mode"]}, {"confidence", detectedKey["confidence"]}});
        const auto alternate = keyFromChords(rows);
        if (alternate.isObject() && (alternate["root"] != primary["root"] || alternate["scale"] != primary["mode"]))
            songKey.getDynamicObject()->setProperty("alt", alternate);
    }
    juce::Array<var> beats, downbeats, curve;
    double minimum = 300, maximum = 0, bpm = 0;
    if (const auto* points = detected["beats"].getArray()) {
        for (const auto& point : *points) {
            const auto t = first + (double)point["seconds"];
            const double local = point["bpm"];
            minimum = std::min(minimum, local);
            maximum = std::max(maximum, local);
            beats.add(record({{"t", t}, {"confidence", point["confidence"]}}));
            curve.add(record({{"t", t}, {"bpm", local}}));
            if ((bool)point["downbeat"]) downbeats.add(t);
        }
        if (beats.size() >= 2)
            bpm = 240. / denominator * (beats.size() - 1) / ((double)beats.getLast()["t"] - (double)beats.getFirst()["t"]);
    }
    progress(.98, "Preparing song preview");
    return record({{"beats", beats}, {"downbeats", downbeats},
        {"meter", record({{"num", numerator}, {"den", denominator}, {"confidence", (double)detected["downbeatConfidence"]}})},
        {"tempo", record({{"bpm", bpm}, {"stable", bpm > 0 && maximum - minimum <= .04 * bpm}, {"curve", curve}})},
        {"key", songKey}, {"chords", rows},
        {"models", record({{"beat", beatModel}, {"chord", chordModel}})}});
}
}
