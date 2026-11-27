/*
    Native adaptation of NNLS-Chroma / Chordino.
    Original algorithm and tables copyright 2008–2010 Matthias Mauch and
    Queen Mary University of London. GPL version 2 or later.
    See third_party/chordino/COPYING and THIRD_PARTY_NOTICES.md.
*/
#include "SongAnalysisDSP.h"
#include "../third_party/chordino/chromamethods.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <string_view>

namespace afm::analysis {
namespace {
constexpr int fftOrder = 14, blockSize = 1 << fftOrder, bins = blockSize / 2, hop = 2048;
constexpr int pitchClasses = 12, chromaSize = 2 * pitchClasses, notes = 84;
constexpr double pi = juce::MathConstants<double>::pi;
constexpr double stay = .99;
constexpr auto mask(std::initializer_list<int> pitches) {
    unsigned value = 0;
    for (int pitch : pitches) value |= 1u << pitch;
    return value;
}
struct Shape {
    const char* quality;
    unsigned bass, chord;
};
// Upstream built-in chord dictionary, in its original state order.
constexpr Shape shapes[] {
    {"major", mask({0}), mask({0, 4, 7})},
    {"major", 0, mask({0, 4, 7})},
    {"minor", mask({0}), mask({0, 3, 7})},
    {"minor", 0, mask({0, 3, 7})},
    {"half_diminished7", mask({10}), mask({0, 3, 6, 10})},
    {"half_diminished7", mask({0}), mask({0, 3, 6, 10})},
    {"sixth", mask({0}), mask({0, 4, 7, 9})},
    {"dominant7", mask({0}), mask({0, 4, 7, 10})},
    {"major7", mask({0}), mask({0, 4, 7, 11})},
    {"minor7", mask({0}), mask({0, 3, 7, 10})},
    {"minor6", mask({0}), mask({0, 3, 7, 9})},
    {"major", mask({4}), mask({0, 4, 7})},
    {"major", mask({7}), mask({0, 4, 7})},
    {"diminished", mask({0}), mask({0, 3, 6})},
    {"augmented", mask({0}), mask({0, 4, 8})},
    {"major", mask({2}), mask({0, 4, 7})},
    {"major", mask({10}), mask({0, 4, 7})},
    {"dominant7", mask({4}), mask({0, 4, 7, 10})}
};
constexpr int noChord = static_cast<int>(std::size(shapes)) * pitchClasses, states = noChord + 1;
constexpr double change = (1. - stay) / (states - 1);
using Chroma = std::array<float, chromaSize>;
using Scores = std::array<double, states>;
using Spectrum = std::vector<float>;

std::array<Chroma, states> chordDictionary() {
    std::array<Chroma, states> dictionary{};
    for (int i = 0; i < noChord; ++i) {
        const auto& shape = shapes[i / pitchClasses];
        for (int pitch = 0; pitch < pitchClasses; ++pitch) {
            const unsigned bit = 1u << ((pitch - i % pitchClasses + pitchClasses) % pitchClasses);
            const bool inChord = (shape.chord & bit) != 0;
            dictionary[i][pitch] = (shape.bass & bit) ? 1.f : inChord ? .5f : 0.f;
            dictionary[i][pitch + pitchClasses] = inChord ? 1.f : 0.f;
        }
    }
    std::fill_n(dictionary.back().begin(), pitchClasses, .5f);
    std::fill_n(dictionary.back().begin() + pitchClasses, pitchClasses, 1.f);
    for (int i = 0; i < states; ++i) {
        auto& profile = dictionary[i];
        float energy = 0;
        for (float tone : profile) energy += tone * tone / chromaSize;
        const float norm = std::sqrt(energy) / (i == noChord ? 1.1f : 1.f);
        for (auto& tone : profile) tone /= norm;
    }
    return dictionary;
}

std::vector<Spectrum> logSpectra(const Audio& audio, int frames, const Progress& progress, float& tuning) {
    struct Weight { int bin, note; float value; };
    std::vector<Weight> kernel;
    {
        std::vector<float> matrix(nNote * bins);
        logFreqMatrix(static_cast<int>(audio.rate), blockSize, matrix.data());
        for (int note = 0; note < nNote; ++note)
            for (int bin = 0; bin < bins; ++bin)
                if (const float weight = matrix[note * bins + bin]; weight > 0) kernel.push_back({bin, note, weight});
    }
    std::vector<float> window(blockSize);
    for (int i = 0; i < blockSize; ++i)
        window[i] = static_cast<float>(.5 - .5 * std::cos(2 * pi * i / blockSize));
    juce::dsp::FFT fft(fftOrder);
    std::vector<float> fftBuffer(blockSize * 2);
    std::vector<Spectrum> spectra;
    spectra.reserve(frames);
    std::array<float, nBPS> mean{};
    const int length = static_cast<int>(audio.samples.size());
    for (int frame = 0; frame < frames; ++frame) {
        if (frame % 64 == 0) progress(.61 + .13 * frame / frames, "Extracting Chordino spectrum");
        for (int i = 0; i < blockSize; ++i) {
            const int at = frame * hop + i - bins;
            fftBuffer[(i + bins) % blockSize] = at >= 0 && at < length ? window[i] * audio.samples[at] : 0.f;
        }
        fft.performFrequencyOnlyForwardTransform(fftBuffer.data(), true);
        auto& spectrum = spectra.emplace_back(nNote, 0.f);
        if (*std::max_element(fftBuffer.begin(), fftBuffer.begin() + bins) >= 2.f)
            for (const auto& entry : kernel)
                spectrum[entry.note] += std::min(fftBuffer[entry.bin], static_cast<float>(blockSize)) * entry.value;
        const float inverse = 1.f / (frame + 1);
        for (auto& value : mean) value *= frame * inverse;
        const int end = static_cast<int>(std::round(nNote * .62 / nBPS)) * nBPS;
        for (int i = 0; i <= end; i += nBPS)
            for (int j = 0; j < nBPS; ++j) mean[j] += spectrum[i + j] * inverse;
    }
    float real = 0, imag = 0;
    for (int i = 0; i < nBPS; ++i) {
        real += mean[i] * static_cast<float>(std::cos(2 * pi * i / nBPS));
        imag += mean[i] * static_cast<float>(std::sin(2 * pi * i / nBPS));
    }
    tuning = static_cast<float>(std::atan2(imag, real) * nBPS / (2 * pi));
    return spectra;
}

class ChromaDecoder {
public:
    explicit ChromaDecoder(float tuning)
        : shift(static_cast<int>(std::floor(tuning))), fraction(tuning - shift),
          dictionary(notes * nNote), working(notes * nNote + padding) {
        dictionaryMatrix(dictionary.data(), .7f);
        constexpr int length = nBPS * 6 + 1;
        float sum = 0;
        for (int i = 0; i < length; ++i) {
            const double weight = .54 - .46 * std::cos(2 * pi * i / (length - 1));
            window.push_back(static_cast<float>(weight));
            sum = static_cast<float>(sum + weight);
        }
        for (auto& weight : window) weight /= sum;
    }

    Chroma decode(const Spectrum& raw) {
        Spectrum tuned(nNote);
        for (int i = 2; i < nNote - 3; ++i)
            tuned[i] = raw[i + shift] * (1 - fraction) + raw[i + shift + 1] * fraction;
        const auto average = SpecialConvolution(tuned, window);
        Spectrum variance(nNote);
        for (int i = 0; i < nNote; ++i) {
            const auto difference = tuned[i] - average[i];
            variance[i] = difference * difference;
        }
        variance = SpecialConvolution(std::move(variance), window);
        std::array<float, nNote + 1> observation{};
        for (int i = 0; i < nNote; ++i)
            observation[i + 1] = variance[i] > 0 ? std::max(0.f, tuned[i] - average[i]) / std::sqrt(variance[i]) : tuned[i];

        std::array<int, notes> significant{};
        int count = 0;
        for (int note = 0; note < notes; ++note) {
            const int at = 1 + nBPS / 2 + 2 + note * nBPS;
            if (observation[at - 1] + observation[at] + observation[at + 1] <= 0.f) continue;
            std::copy_n(dictionary.data() + note * nNote, nNote, working.data() + padding + count * nNote);
            significant[count++] = note;
        }
        Chroma chroma{};
        if (count == 0) return chroma;
        // The upstream translated Fortran solver indexes arrays from one.
        std::array<float, notes + 1> activations{}, dual{};
        std::array<float, nNote + 1> scratch{};
        std::array<int, notes + 1> order{};
        float residual = 0;
        int mode = 0;
        nnls(working.data() + padding, nNote, nNote, count, observation.data() + 1,
             activations.data() + 1, &residual, dual.data() + 1, scratch.data() + 1, order.data() + 1, &mode);
        for (int j = 0; j < count; ++j) {
            const int note = significant[j];
            const float level = activations[j + 1];
            chroma[note % pitchClasses] += level * basswindow[note];
            chroma[note % pitchClasses + pitchClasses] += level * treblewindow[note];
        }
        return chroma;
    }

private:
    static constexpr int padding = nNote + 1;
    int shift;
    float fraction;
    std::vector<float> dictionary, working, window;
};

void normalize(Scores& scores) {
    const double total = std::accumulate(scores.begin(), scores.end(), 0.);
    for (auto& score : scores) score /= total;
}

Scores emissionsFor(const Chroma& chroma, const std::array<Chroma, states>& dictionary) {
    Scores result{};
    for (int i = 0; i < states; ++i) {
        double match = 0;
        for (int j = 0; j < chromaSize; ++j) match += chroma[j] * dictionary[i][j];
        if (i == noChord) match *= .7;
        result[i] = std::pow(1.3, std::clamp(match, 0., 200.));
    }
    normalize(result);
    return result;
}

std::vector<int> viterbi(const std::vector<Scores>& input) {
    std::vector<std::array<int, states>> path(input.size());
    Scores delta{};
    delta[noChord] = 1.;
    for (size_t frame = 1; frame < input.size(); ++frame) {
        const int best = static_cast<int>(std::max_element(delta.begin(), delta.end()) - delta.begin());
        const double jump = delta[best] * change;
        for (int state = 0; state < states; ++state) {
            const double same = delta[state] * stay;
            const bool keep = same > jump || (same == jump && state < best);
            path[frame][state] = keep ? state : best;
            delta[state] = (keep ? same : jump) * input[frame][state];
        }
        normalize(delta);
    }
    int label = static_cast<int>(std::max_element(delta.begin(), delta.end()) - delta.begin());
    std::vector<int> decoded(input.size());
    for (size_t frame = input.size(); frame-- > 0;) {
        decoded[frame] = label;
        label = path[frame][label];
    }
    return decoded;
}

std::vector<Scores> posterior(const std::vector<Scores>& input) {
    std::vector<Scores> result(input.size());
    result.front()[noChord] = 1.;
    for (size_t frame = 1; frame < input.size(); ++frame) {
        for (int state = 0; state < states; ++state)
            result[frame][state] = input[frame][state] * (change + (stay - change) * result[frame - 1][state]);
        normalize(result[frame]);
    }
    Scores backward;
    backward.fill(1. / states);
    for (size_t frame = input.size(); frame-- > 0;) {
        double total = 0.;
        for (int state = 0; state < states; ++state) {
            result[frame][state] *= backward[state];
            backward[state] *= input[frame][state];
            total += backward[state];
        }
        normalize(result[frame]);
        for (auto& value : backward) value = change + (stay - change) * value / total;
    }
    return result;
}

struct Label {
    int root, bass;
    const char* quality;
    bool operator==(const Label& other) const {
        return root == other.root && bass == other.bass && std::string_view(quality) == other.quality;
    }
};

Label labelFor(int state) {
    const auto& shape = shapes[state / pitchClasses];
    const int root = (state % pitchClasses + 9) % pitchClasses; // A-based chroma to C-based bridge pitch class
    int bass = -1;
    for (int pitch = 1; pitch < pitchClasses; ++pitch)
        if (shape.bass & (1u << pitch)) bass = (root + pitch) % pitchClasses;
    return {root, bass, shape.quality};
}

var chordCandidate(const Label& label, double confidence) {
    return record({{"root", label.root}, {"quality", label.quality},
        {"bass", label.bass >= 0 ? var(label.bass) : var()}, {"confidence", confidence}});
}
}

juce::Array<var> chordinoChords(const Audio& audio, double first, const Progress& progress) {
    need(!audio.samples.empty(), "Chordino needs audio");
    // The reference consumes 1024-sample input chunks and flushes one
    // padded FFT frame after the last complete window.
    constexpr int inputChunk = 1024;
    const int fed = static_cast<int>((audio.samples.size() + inputChunk - 1) / inputChunk) * inputChunk;
    const int frames = fed < blockSize ? 1 : (fed - blockSize) / hop + 2;
    float tuning = 0.;
    const auto spectra = logSpectra(audio, frames, progress, tuning);
    ChromaDecoder decoder(tuning);
    const auto dictionary = chordDictionary();
    std::vector<Scores> likelihood;
    likelihood.reserve(frames);
    for (int frame = 0; frame < frames; ++frame) {
        if (frame % 32 == 0) progress(.74 + .21 * frame / frames, "Matching Chordino chord profiles");
        likelihood.push_back(emissionsFor(decoder.decode(spectra[frame]), dictionary));
    }
    auto path = viterbi(likelihood);
    path.back() = noChord; // Upstream closes the final chord at the last analysis frame.
    const auto probabilities = posterior(likelihood);
    std::array<Label, noChord> labels{};
    for (int state = 0; state < noChord; ++state) labels[state] = labelFor(state);

    juce::Array<var> result;
    for (int begin = 0; begin < frames;) {
        const int selected = path[begin];
        int end = begin + 1;
        while (end < frames && (path[end] == selected
            || (selected != noChord && path[end] != noChord && labels[path[end]] == labels[selected]))) ++end;
        if (selected != noChord) {
            struct Ranked { Label label; double probability; };
            std::vector<Ranked> ranked;
            const auto selectedLabel = labels[selected];
            for (int state = 0; state < noChord; ++state) {
                auto same = std::find_if(ranked.begin(), ranked.end(), [&](const auto& value) { return value.label == labels[state]; });
                if (same == ranked.end()) {
                    ranked.push_back({labels[state], 0.});
                    same = std::prev(ranked.end());
                }
                for (int frame = begin; frame < end; ++frame)
                    same->probability += probabilities[frame][state] / (end - begin);
            }
            const auto chosen = std::find_if(ranked.begin(), ranked.end(), [&](const auto& item) { return item.label == selectedLabel; });
            auto chord = chordCandidate(chosen->label, chosen->probability);
            ranked.erase(chosen);
            std::partial_sort(ranked.begin(), ranked.begin() + 3, ranked.end(),
                [](const auto& a, const auto& b) { return a.probability > b.probability; });
            juce::Array<var> alternatives;
            for (int i = 0; i < 3; ++i) alternatives.add(chordCandidate(ranked[i].label, ranked[i].probability));
            auto* fields = chord.getDynamicObject();
            fields->setProperty("start", first + begin * hop / audio.rate);
            fields->setProperty("end", first + end * hop / audio.rate);
            fields->setProperty("alternatives", alternatives);
            result.add(chord);
        }
        begin = end;
    }
    return result;
}
}
