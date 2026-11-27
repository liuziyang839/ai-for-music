#include "SmartTempoDSP.h"
#include <array>
#include <numeric>

namespace afm::analysis {
namespace {
double middle(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

std::vector<BeatOnset> onsetEnvelope(const Audio& audio, const Progress& progress) {
    const int hop = std::max(1, (int)std::llround(audio.rate * .001));
    const size_t frames = (audio.samples.size() + hop - 1) / hop;
    std::vector<double> energy(frames), bass(frames), envelope(frames), novelty(frames);
    const double coefficient = 1 - std::exp(-2 * juce::MathConstants<double>::pi * 180 / audio.rate);
    double low = 0;
    for (size_t frame = 0; frame < frames; ++frame) {
        if (frame % 1000 == 0) progress(.16 + .25 * frame / frames, "Extracting beat onset envelope");
        const auto end = std::min(audio.samples.size(), (frame + 1) * hop);
        for (size_t sample = frame * hop; sample < end; ++sample) {
            const double value = audio.samples[sample];
            low += coefficient * (value - low);
            energy[frame] += value * value / hop;
            bass[frame] += low * low / hop;
        }
    }
    for (size_t frame = 0; frame < frames; ++frame) {
        double sum = 0;
        const auto end = std::min(frames, frame + 4);
        for (size_t i = frame; i < end; ++i) sum += energy[i];
        envelope[frame] = std::sqrt(sum / (end - frame));
        double before = 0;
        const auto first = frame > 32 ? frame - 32 : 0;
        const auto last = frame > 5 ? frame - 5 : 0;
        for (auto i = first; i < last; ++i) before += envelope[i];
        before /= std::max<size_t>(1, last - first);
        if (envelope[frame] > before * 1.35) novelty[frame] = envelope[frame] - before;
    }
    const auto maximum = *std::max_element(novelty.begin(), novelty.end());
    need(maximum > 1e-7, "Smart Tempo needs audible attacks");
    std::vector<BeatOnset> attacks;
    for (size_t frame = 0; frame < frames; ++frame) {
        if (novelty[frame] < maximum * .025) continue;
        const auto first = frame > 8 ? frame - 8 : 0;
        const auto end = std::min(frames, frame + 9);
        const auto peak = std::max_element(novelty.begin() + first, novelty.begin() + end);
        if ((size_t)std::distance(novelty.begin(), peak) != frame) continue;
        const auto baselineAt = frame > 28 ? frame - 28 : 0;
        const double baseline = envelope[baselineAt];
        const double threshold = baseline + (envelope[frame] - baseline) * .12;
        auto edge = frame;
        while (edge > baselineAt && envelope[edge - 1] > threshold) --edge;
        // The four-frame lookahead begins up to three milliseconds before the attack.
        const double seconds = std::max(0., (edge * hop / audio.rate) + .001);
        double power = 0, lowPower = 0;
        for (auto i = edge; i < std::min(frames, edge + 45); ++i) {
            power += energy[i];
            lowPower += bass[i];
        }
        BeatOnset onset{seconds, std::sqrt(power), std::sqrt(lowPower)};
        if (!attacks.empty() && seconds - attacks.back().seconds < .055) {
            if (onset.strength > attacks.back().strength) attacks.back() = onset;
        } else attacks.push_back(onset);
    }
    return attacks;
}

double initialPeriod(const std::vector<BeatOnset>& onsets, double minimum, double maximum, double strengthScale) {
    constexpr int bins = 160;
    std::array<double, bins> scores{};
    const double first = std::log(minimum), step = std::log(maximum / minimum) / (bins - 1);
    for (size_t i = 1; i < onsets.size() && onsets[i].seconds < onsets.front().seconds + 10; ++i) {
        for (int j = (int)i - 1; j >= 0; --j) {
            const double interval = onsets[i].seconds - onsets[(size_t)j].seconds;
            if (interval > maximum * 1.05) break;
            if (interval < minimum * .95) continue;
            const double center = (std::log(interval) - first) / step;
            for (int bin = std::max(0, (int)center - 6); bin <= std::min(bins - 1, (int)center + 6); ++bin) {
                const double distance = (bin - center) * step / .035;
                // Chord/downbeat accents must not turn a bar period into the pulse prior.
                scores[(size_t)bin] += std::min(onsets[i].strength, strengthScale)
                    * std::min(onsets[(size_t)j].strength, strengthScale)
                    * std::exp(-.5 * distance * distance) / std::sqrt(interval);
            }
        }
    }
    const auto best = std::distance(scores.begin(), std::max_element(scores.begin(), scores.end()));
    return std::exp(first + best * step);
}

struct BeatState {
    double score, period;
    int previousOnset = -1, previousState = -1, gap = 1;
};
}

var tempoCurve(const std::vector<BeatOnset>& onsets, double duration, int beatsPerBar,
               double beatUnit, const Progress& progress) {
    need(onsets.size() >= 4 && onsets.size() <= 20000, "Smart Tempo needs 4 to 20000 distinct attacks");
    need(beatsPerBar >= 1 && beatsPerBar <= 32 && beatUnit > 0, "Invalid beat meter");
    std::vector<double> strengths;
    for (const auto& onset : onsets) strengths.push_back(onset.strength);
    const double scale = std::max(1e-12, middle(strengths));
    const double minimumPeriod = 60 * beatUnit / 300, maximumPeriod = 60 * beatUnit / 20;
    const double seed = initialPeriod(onsets, minimumPeriod, maximumPeriod, scale);
    std::vector<std::vector<BeatState>> states(onsets.size());
    int last = 0, lastState = 0;
    double bestScore = -1e30;
    for (size_t i = 0; i < onsets.size(); ++i) {
        if (i % 32 == 0) progress(.43 + .42 * i / onsets.size(), "Tracking variable tempo beats");
        const double reward = std::clamp(onsets[i].strength / scale, .02, 1.8) - .52;
        std::array<std::optional<BeatState>, 96> choices;
        states[i].push_back({reward - .15 * (onsets[i].seconds - onsets.front().seconds) / seed, seed});
        for (int j = (int)i - 1; j >= 0; --j) {
            const double interval = onsets[i].seconds - onsets[(size_t)j].seconds;
            if (interval > std::min(8., maximumPeriod * 4)) break;
            for (int gap = 1; gap <= 4; ++gap) {
                const double period = interval / gap;
                if (period < minimumPeriod || period > maximumPeriod) continue;
                const int bin = std::clamp((int)(95 * std::log(period / minimumPeriod)
                    / std::log(maximumPeriod / minimumPeriod)), 0, 95);
                for (size_t k = 0; k < states[(size_t)j].size(); ++k) {
                    const auto& previous = states[(size_t)j][k];
                    const double change = std::log(period / previous.period);
                    const double prior = std::log(period / seed);
                    const double changeCost = previous.previousOnset < 0 ? 0 : 7 * change * change;
                    const double priorCost = previous.previousOnset < 0 ? .16 * prior * prior : 0;
                    const double score = previous.score + reward - changeCost
                        - priorCost - .3 * (gap - 1);
                    if (!choices[(size_t)bin] || score > choices[(size_t)bin]->score)
                        choices[(size_t)bin] = BeatState{score, period, j, (int)k, gap};
                }
            }
        }
        for (const auto& choice : choices) if (choice) states[i].push_back(*choice);
        std::sort(states[i].begin(), states[i].end(), [](const auto& a, const auto& b) { return a.score > b.score; });
        if (states[i].size() > 16) states[i].resize(16);
        if (states[i].front().score > bestScore) {
            last = (int)i;
            lastState = 0;
            bestScore = states[i].front().score;
        }
    }
    struct TrackedBeat { double seconds, strength, bass, confidence; };
    std::vector<TrackedBeat> beats;
    for (int i = last, state = lastState; i >= 0;) {
        const auto& chosen = states[(size_t)i][(size_t)state];
        const auto& onset = onsets[(size_t)i];
        beats.push_back({onset.seconds, onset.strength, onset.bass,
            std::clamp(onset.strength / scale, .1, 1.)});
        for (int missing = 1; missing < chosen.gap; ++missing)
            beats.push_back({onset.seconds - chosen.period * missing, 0, 0, .2});
        i = chosen.previousOnset;
        state = chosen.previousState;
    }
    std::reverse(beats.begin(), beats.end());
    need(beats.size() >= 4 && beats.size() <= 4096, "No reliable beat path was found");
    std::vector<double> accents((size_t)beatsPerBar), counts((size_t)beatsPerBar);
    for (size_t i = 0; i < beats.size(); ++i) {
        accents[i % beatsPerBar] += beats[i].strength + .35 * beats[i].bass;
        ++counts[i % beatsPerBar];
    }
    for (int i = 0; i < beatsPerBar; ++i) accents[(size_t)i] /= std::max(1., counts[(size_t)i]);
    const int downbeat = (int)std::distance(accents.begin(), std::max_element(accents.begin(), accents.end()));
    auto ranked = accents;
    std::sort(ranked.begin(), ranked.end(), std::greater<double>());
    const double downbeatConfidence = beatsPerBar == 1 ? 1 : std::clamp(
        (ranked[0] - ranked[1]) / std::max(1e-12, ranked[0]), 0., 1.);
    juce::Array<var> rows;
    std::vector<double> periods;
    double confidence = 0;
    for (size_t i = 0; i < beats.size(); ++i) {
        const double period = i + 1 < beats.size() ? beats[i + 1].seconds - beats[i].seconds
            : beats[i].seconds - beats[i - 1].seconds;
        periods.push_back(period);
        confidence += beats[i].confidence;
        rows.add(record({{"seconds", beats[i].seconds}, {"confidence", beats[i].confidence},
            {"bpm", 60 * beatUnit / period}, {"downbeat", (int)(i % beatsPerBar) == downbeat}}));
    }
    progress(.97, "Beat curve complete");
    return record({{"beats", rows}, {"downbeatIndex", downbeat}, {"beatsPerBar", beatsPerBar},
        {"beatUnit", beatUnit}, {"bpm", 60 * beatUnit / middle(periods)},
        {"confidence", confidence / beats.size()}, {"downbeatConfidence", downbeatConfidence},
        {"audioSeconds", duration}});
}

var tempoCurve(const Audio& audio, int beatsPerBar, double beatUnit, const Progress& progress, bool alignDownbeats) {
    const auto attacks = onsetEnvelope(audio, progress);
    auto result = tempoCurve(attacks, audio.seconds(), beatsPerBar, beatUnit, progress);
    if (!alignDownbeats) return result;

    // A sustained instrument can peak after a simultaneous percussive accent.
    // Keep the tracked pulse path and prefer a nearby, stronger bar attack.
    auto* beats = result["beats"].getArray();
    const auto weight = [](const BeatOnset& onset) { return onset.strength + .35 * onset.bass; };
    const double shortest = 60 * beatUnit / 300, longest = 60 * beatUnit / 20;
    for (int i = 0; i < beats->size(); ++i) {
        const auto& point = beats->getReference(i);
        if (!(bool)point["downbeat"]) continue;
        const double seconds = point["seconds"];
        const auto first = std::lower_bound(attacks.begin(), attacks.end(), seconds - .115,
            [](const auto& a, double t) { return a.seconds < t; });
        double bestWeight = 0, currentWeight = 0, candidate = seconds;
        for (auto it = first; it != attacks.end() && it->seconds <= seconds + .015; ++it) {
            if (std::abs(it->seconds - seconds) < .006) currentWeight = std::max(currentWeight, weight(*it));
            if (weight(*it) > bestWeight) {
                candidate = it->seconds;
                bestWeight = weight(*it);
            }
        }
        if (candidate >= seconds - .012 || bestWeight < 1.12 * currentWeight) continue;
        const auto fits = [=](double interval) { return interval >= shortest && interval <= longest; };
        if ((i > 0 && !fits(candidate - (double)beats->getReference(i - 1)["seconds"]))
            || (i + 1 < beats->size() && !fits((double)beats->getReference(i + 1)["seconds"] - candidate))) continue;
        point.getDynamicObject()->setProperty("seconds", candidate);
    }
    for (int i = 0; i < beats->size(); ++i) {
        const int left = std::min(i, beats->size() - 2);
        const double period = (double)beats->getReference(left + 1)["seconds"] - (double)beats->getReference(left)["seconds"];
        beats->getReference(i).getDynamicObject()->setProperty("bpm", 60 * beatUnit / period);
    }
    return result;
}
}
