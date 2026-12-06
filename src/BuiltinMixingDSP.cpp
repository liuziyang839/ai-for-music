// Compressor, de-esser, transient shaper, stereo imager and reverb: the mixing
// processors that complete the built-in set next to BuiltinDynamicsDSP.cpp.
// Every parameter is in physical units (dB, ms, Hz, %, s) so AI clients and
// offline experiments can reason about values without per-plugin calibration.
#include "BuiltinDynamicsDSP.h"
#include <cmath>

namespace afm::builtin {
namespace {
float dbGain(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
float toDb(float gain) noexcept { return 20.0f * std::log10(std::max(gain, 1.e-12f)); }
int samples(double rate, float ms) noexcept { return std::max(0, (int)std::lround(rate * ms * .001)); }
float timeCoefficient(double rate, float ms) noexcept {
    return ms <= 0 ? 0.0f : std::exp(-1.0f / (float)(rate * ms * .001));
}
float follow(float state, float input, float attack, float release) noexcept {
    const auto coefficient = input > state ? attack : release;
    return coefficient * state + (1 - coefficient) * input;
}
}

// ---------------- compressor ----------------
void CompressorDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    highpass.prepare({rate, (juce::uint32)blockSize, 2});
    highpass.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    reset();
}
void CompressorDSP::reset() noexcept { highpass.reset(); power = {}; fast = {}; slow = {}; reduction = {}; }
float CompressorDSP::staticGainDb(float level, float threshold, float ratio, float knee) noexcept {
    const auto over = level - threshold, slope = 1 / std::max(1.0f, ratio) - 1;
    if (2 * over <= -knee) return 0;
    if (knee > 0 && 2 * std::abs(over) <= knee) {
        const auto d = over + knee / 2;
        return slope * d * d / (2 * knee);
    }
    return slope * over;
}
// Half the reduction a full-scale (0 dBFS) signal would receive.
float CompressorDSP::autoMakeupDb(const Values& p) noexcept {
    return -.5f * staticGainDb(0, p[compThreshold], p[compRatio], p[compKnee]);
}
void CompressorDSP::process(juce::AudioBuffer<float>& audio, const juce::AudioBuffer<float>& sidechain,
                            int frames, const Values& p) noexcept {
    const auto threshold = p[compThreshold], ratio = p[compRatio], knee = p[compKnee];
    const bool autoRelease = p[compAutoRelease] >= .5f, rms = p[compDetector] >= .5f, listen = p[compListen] >= .5f;
    const auto attack = timeCoefficient(rate, p[compAttack]);
    const auto release = timeCoefficient(rate, autoRelease ? p[compRelease] * .5f : p[compRelease]);
    // The slow envelope only charges on sustained reduction (300 ms) and then releases 4x slower.
    const auto slowAttack = timeCoefficient(rate, std::max(300.0f, p[compAttack])),
               slowRelease = timeCoefficient(rate, p[compRelease] * 4);
    const auto rmsCoefficient = timeCoefficient(rate, 10);
    const bool filtered = p[compHighpass] > 20.5f;
    highpass.setCutoffFrequency(std::min(p[compHighpass], (float)rate * .45f));
    const auto makeup = dbGain(p[compMakeup] + (p[compAutoMakeup] >= .5f ? autoMakeupDb(p) : 0.0f));
    float maximumReduction = 0;
    for (int i = 0; i < frames; ++i) {
        std::array<float, 2> key{}, target{};
        for (int c = 0; c < 2; ++c) {
            const auto raw = sidechain.getSample(c, i);
            const auto high = highpass.processSample(c, raw);
            key[(size_t)c] = filtered ? high : raw;
            float level;
            if (rms) {
                power[(size_t)c] = rmsCoefficient * power[(size_t)c] + (1 - rmsCoefficient) * key[(size_t)c] * key[(size_t)c];
                level = std::sqrt(power[(size_t)c]);
            } else level = std::abs(key[(size_t)c]);
            target[(size_t)c] = staticGainDb(toDb(level), threshold, ratio, knee);
        }
        const auto linked = std::min(target[0], target[1]);
        for (int c = 0; c < 2; ++c) {
            const auto t = target[(size_t)c] + p[compLink] * (linked - target[(size_t)c]);
            // Gain values are <= 0 dB: a lower target is more reduction, i.e. the attack branch.
            fast[(size_t)c] = t < fast[(size_t)c] ? attack * fast[(size_t)c] + (1 - attack) * t
                                                  : release * fast[(size_t)c] + (1 - release) * t;
            auto gainDb = fast[(size_t)c];
            if (autoRelease) {
                slow[(size_t)c] = t < slow[(size_t)c] ? slowAttack * slow[(size_t)c] + (1 - slowAttack) * t
                                                      : slowRelease * slow[(size_t)c] + (1 - slowRelease) * t;
                gainDb = std::min(gainDb, slow[(size_t)c]);
            }
            const auto dry = audio.getSample(c, i);
            const auto wet = dry * dbGain(gainDb) * makeup;
            audio.setSample(c, i, listen ? key[(size_t)c] : dry + p[compMix] * (wet - dry));
            maximumReduction = std::max(maximumReduction, -gainDb);
        }
    }
    highpass.snapToZero();
    reduction = {maximumReduction, 0, 0, 0};
}

// ---------------- de-esser ----------------
void DeesserDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    const juce::dsp::ProcessSpec spec{rate, (juce::uint32)blockSize, 2};
    programme.prepare(spec); detector.prepare(spec);
    reset();
}
void DeesserDSP::reset() noexcept { programme.reset(); detector.reset(); envelope = 0; reduction = {}; }
void DeesserDSP::process(juce::AudioBuffer<float>& audio, const juce::AudioBuffer<float>& sidechain,
                         int frames, const Values& p) noexcept {
    const auto frequency = juce::jlimit(20.0f, (float)rate * .45f, p[deFrequency]);
    programme.setCutoffFrequency(frequency); detector.setCutoffFrequency(frequency);
    const auto attack = timeCoefficient(rate, .5f), release = timeCoefficient(rate, p[deRelease]);
    const bool split = p[deMode] < .5f, listen = p[deListen] >= .5f;
    float maximumReduction = 0;
    for (int i = 0; i < frames; ++i) {
        std::array<float, 2> low{}, high{}, keyHigh{};
        float level = 0;
        for (int c = 0; c < 2; ++c) {
            float keyLow;
            programme.processSample(c, audio.getSample(c, i), low[(size_t)c], high[(size_t)c]);
            detector.processSample(c, sidechain.getSample(c, i), keyLow, keyHigh[(size_t)c]);
            level = std::max(level, std::abs(keyHigh[(size_t)c]));
        }
        const auto target = juce::jlimit(0.0f, p[deRange], toDb(level) - p[deThreshold]);
        envelope = follow(envelope, target, attack, release);
        const auto gain = dbGain(-envelope);
        for (int c = 0; c < 2; ++c)
            audio.setSample(c, i, listen ? keyHigh[(size_t)c]
                : split ? low[(size_t)c] + high[(size_t)c] * gain : audio.getSample(c, i) * gain);
        maximumReduction = std::max(maximumReduction, envelope);
    }
    programme.snapToZero(); detector.snapToZero();
    reduction = {maximumReduction, 0, 0, 0};
}

// ---------------- transient shaper ----------------
void TransientDSP::prepare(double sampleRate, int) { rate = sampleRate; reset(); }
void TransientDSP::reset() noexcept {
    power = attackFast = attackSlow = releaseFast = releaseSlow = 0; reduction = {}; upward = {};
}
void TransientDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const auto smoothing = timeCoefficient(rate, 3);
    const auto quick = timeCoefficient(rate, .5f), slowRise = timeCoefficient(rate, 25), shared = timeCoefficient(rate, 60);
    const auto fastFall = timeCoefficient(rate, 25), slowFall = timeCoefficient(rate, 250);
    const auto attackAmount = p[trAttack] / 100, sustainAmount = p[trSustain] / 100;
    const auto output = dbGain(p[trOutput]);
    float lowest = 0, highest = 0;
    for (int i = 0; i < frames; ++i) {
        const auto l = audio.getSample(0, i), r = audio.getSample(1, i);
        power = smoothing * power + (1 - smoothing) * std::max(l * l, r * r);
        const auto level = std::sqrt(power);
        attackFast = follow(attackFast, level, quick, shared);
        attackSlow = follow(attackSlow, level, slowRise, shared);
        releaseFast = follow(releaseFast, level, quick, fastFall);
        releaseSlow = follow(releaseSlow, level, quick, slowFall);
        float gainDb = 0;
        if (releaseSlow > 1.e-5f) {  // below -100 dBFS there is nothing to shape
            const auto onset = std::max(0.0f, toDb(attackFast) - toDb(attackSlow));
            const auto tail = std::max(0.0f, toDb(releaseSlow) - toDb(releaseFast));
            gainDb = juce::jlimit(-15.0f, 15.0f, attackAmount * onset + sustainAmount * tail);
        }
        const auto gain = dbGain(gainDb) * output;
        audio.setSample(0, i, l * gain); audio.setSample(1, i, r * gain);
        lowest = std::min(lowest, gainDb); highest = std::max(highest, gainDb);
    }
    reduction = {-lowest, 0, 0, 0}; upward = {highest, 0, 0, 0};
}

// ---------------- stereo imager ----------------
void ImagerDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    const juce::dsp::ProcessSpec spec{rate, (juce::uint32)blockSize, 1};
    side.prepare(spec); mid.prepare(spec);
    mid.setType(juce::dsp::LinkwitzRileyFilterType::allpass);
    reset();
}
void ImagerDSP::reset() noexcept { side.reset(); mid.reset(); sumLR = sumLL = sumRR = 0; correlation = 1; reduction = {}; }
void ImagerDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const auto width = p[imWidth] / 100, output = dbGain(p[imOutput]);
    const bool mono = p[imMonoBelow] > 20.5f;
    const auto frequency = juce::jlimit(20.0f, (float)rate * .45f, p[imMonoBelow]);
    side.setCutoffFrequency(frequency); mid.setCutoffFrequency(frequency);
    const auto meter = std::exp(-1.0 / (rate * .3));
    for (int i = 0; i < frames; ++i) {
        const auto l = audio.getSample(0, i), r = audio.getSample(1, i);
        auto m = (l + r) * .5f, s = (l - r) * .5f;
        // The crossover always runs so switching mono bass on does not start from cold filter state.
        float sideLow, sideHigh;
        side.processSample(0, s, sideLow, sideHigh);
        const auto midPhased = mid.processSample(0, m);
        if (mono) { s = sideHigh; m = midPhased; }
        s *= width;
        const auto left = (m + s) * output, right = (m - s) * output;
        audio.setSample(0, i, left); audio.setSample(1, i, right);
        sumLR = meter * sumLR + (1 - meter) * (double)left * right;
        sumLL = meter * sumLL + (1 - meter) * (double)left * left;
        sumRR = meter * sumRR + (1 - meter) * (double)right * right;
    }
    side.snapToZero(); mid.snapToZero();
    const auto energy = sumLL * sumRR;
    correlation = energy > 1.e-18 ? (float)juce::jlimit(-1.0, 1.0, sumLR / std::sqrt(energy)) : 1.0f;
}

// ---------------- reverb ----------------
namespace {
// Mutually prime-ish line lengths (ms at size 0.5 scale 1.0) and input diffusers.
constexpr float lineMs[ReverbDSP::lines]{29.7f, 37.1f, 41.1f, 43.7f, 53.1f, 59.9f, 67.3f, 73.1f};
constexpr float diffuserMs[2][4]{{4.77f, 3.59f, 12.73f, 9.31f}, {4.91f, 3.73f, 12.29f, 9.67f}};
constexpr float maximumScale = 1.65f, maximumModulationMs = .4f;
constexpr float leftTaps[ReverbDSP::lines]{1, -1, 1, -1, 1, -1, 1, -1};
constexpr float rightTaps[ReverbDSP::lines]{1, 1, -1, -1, 1, 1, -1, -1};
// Early reflections: eight taps per side of the pre-delayed input, the hall pattern in ms with alternating signs
// (walls flip the phase), spread and decaying like a shoebox image-source series. Other types shrink the pattern.
struct Tap { float ms, gain; };
constexpr Tap earlyTaps[2][8]{
    {{7.1f, .84f}, {11.9f, -.72f}, {17.3f, .63f}, {23.8f, -.55f}, {31.6f, .47f}, {41.2f, -.4f}, {52.9f, .33f}, {67.4f, -.27f}},
    {{8.3f, -.8f}, {13.1f, .7f}, {19.6f, -.6f}, {26.2f, .52f}, {35.0f, -.45f}, {44.7f, .38f}, {57.3f, -.31f}, {71.9f, .25f}}};
constexpr float earlyNorm = .63f;  // 1 / sqrt(sum of squared gains): unit energy at early = 1
constexpr float earlyMaximumMs = 71.9f * 1.4f + 1;
// Per type (hall, room, chamber, plate): line scale, early pattern scale, extra input diffusion.
constexpr float typeLineScale[4]{1.0f, .5f, .72f, .6f};
constexpr float typeEarlyScale[4]{1.0f, .35f, .6f, .16f};
constexpr float typeDensity[4]{0, 0, .04f, .1f};
float sizeScale(float size) noexcept { return .35f + 1.3f * size; }
void hadamard(std::array<float, ReverbDSP::lines>& x) noexcept {
    for (int span = 1; span < ReverbDSP::lines; span *= 2)
        for (int start = 0; start < ReverbDSP::lines; start += 2 * span)
            for (int k = start; k < start + span; ++k) {
                const auto a = x[(size_t)k], b = x[(size_t)(k + span)];
                x[(size_t)k] = a + b; x[(size_t)(k + span)] = a - b;
            }
    for (auto& v : x) v *= .35355339f;  // 1/sqrt(8): orthogonal, lossless
}
}
float ReverbDSP::typeScale(int type) noexcept { return typeLineScale[juce::jlimit(0, 3, type)]; }
float ReverbDSP::Allpass::process(float x, float g) noexcept {
    const auto delayed = buffer[(size_t)position];
    const auto w = x + g * delayed;
    buffer[(size_t)position] = w;
    if (++position == (int)buffer.size()) position = 0;
    return delayed - g * w;
}
void ReverbDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    const auto longest = lineMs[lines - 1] * maximumScale + maximumModulationMs;
    for (auto& line : network) line.buffer.assign((size_t)samples(rate, longest) + 6, 0.0f);
    for (int c = 0; c < 2; ++c)
        for (int k = 0; k < 4; ++k) diffusers[(size_t)c][(size_t)k].buffer.assign((size_t)std::max(1, samples(rate, diffuserMs[c][k])), 0.0f);
    predelay.prepare(samples(rate, 250));
    early.prepare(samples(rate, earlyMaximumMs) + 2);
    const juce::dsp::ProcessSpec spec{rate, (juce::uint32)blockSize, 2};
    lowCut.prepare(spec); highCut.prepare(spec);
    lowCut.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    highCut.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    reset();
}
void ReverbDSP::reset() noexcept {
    for (size_t l = 0; l < network.size(); ++l) {
        auto& line = network[l];
        std::fill(line.buffer.begin(), line.buffer.end(), 0.0f);
        line.write = 0; line.filterState = 0; line.lowState = 0; line.phase = l * .7;
    }
    for (auto& channel : diffusers) for (auto& a : channel) { std::fill(a.buffer.begin(), a.buffer.end(), 0.0f); a.position = 0; }
    predelay.reset(); early.reset(); lowCut.reset(); highCut.reset();
    smoothedSize = -1; freezeAmount = -1; duckEnvelope = 0; reduction = {};  // -1: take the first block's setting at once
}
void ReverbDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& values, bool extended) noexcept {
    // Callers that know only the classic nine values get the neutral defaults for the rest.
    Values p = values;
    if (!extended) {
        p[rvType] = 0; p[rvEarly] = 0; p[rvDiffusion] = .8f; p[rvBass] = 1; p[rvCrossover] = 300; p[rvFreeze] = 0; p[rvDuck] = 0;
    }
    const auto type = juce::jlimit(0, 3, (int)std::lround(p[rvType]));
    const auto targetScale = sizeScale(juce::jlimit(0.0f, 1.0f, p[rvSize])) * typeLineScale[type];
    if (smoothedSize < 0) smoothedSize = targetScale;
    const auto sizeCoefficient = timeCoefficient(rate, 80);
    const auto decay = std::max(.05f, p[rvDecay]);
    const auto decayHigh = std::max(.05f, decay * (1 - .92f * p[rvDamping]));
    const auto decayBass = std::max(.05f, decay * juce::jlimit(.5f, 2.5f, p[rvBass]));
    const auto useShelf = std::abs(p[rvBass] - 1) > 1.e-4f;
    const auto shelfCoefficient = 1 - std::exp(-juce::MathConstants<float>::twoPi * juce::jlimit(20.0f, (float)rate * .2f, p[rvCrossover]) / (float)rate);
    const auto depth = p[rvModulation] * maximumModulationMs * .001f * (float)rate;
    const auto delaySamples = samples(rate, p[rvPredelay]);
    const auto diffusion = juce::jlimit(0.0f, .8f, .75f * juce::jlimit(0.0f, 1.0f, p[rvDiffusion]) + typeDensity[type]);
    lowCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[rvLowCut]));
    highCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[rvHighCut]));
    const bool useLowCut = p[rvLowCut] > 20.5f, useHighCut = p[rvHighCut] < 19999.5f;
    const auto mix = p[rvMix], width = p[rvWidth];
    const auto earlyLevel = juce::jlimit(0.0f, 1.0f, p[rvEarly]) * earlyNorm;
    const auto freezeTarget = p[rvFreeze] >= .5f ? 1.0f : 0.0f, freezeCoefficient = timeCoefficient(rate, 30);
    if (freezeAmount < 0) freezeAmount = freezeTarget;
    const auto duckAttack = timeCoefficient(rate, 5), duckRelease = timeCoefficient(rate, 250);
    const auto duckDepth = juce::jlimit(0.0f, 24.0f, p[rvDuck]);
    std::array<std::array<int, 8>, 2> earlyDelay{};
    if (earlyLevel > 0) {
        const auto scale = (.6f + .8f * juce::jlimit(0.0f, 1.0f, p[rvSize])) * typeEarlyScale[type];
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < 8; ++k)
                earlyDelay[(size_t)c][(size_t)k] = juce::jlimit(1, early.capacity() - 1, samples(rate, earlyTaps[c][k].ms * scale));
    }
    std::array<float, lines> length{}, dcGain{}, pole{}, increment{}, shelf{};
    for (size_t l = 0; l < (size_t)lines; ++l) increment[l] = (float)(juce::MathConstants<double>::twoPi * (.31 + .11 * l) / rate);
    auto configure = [&] {
        for (size_t l = 0; l < (size_t)lines; ++l) {
            length[l] = lineMs[l] * smoothedSize * .001f * (float)rate;
            // One-pole absorption H(z) = b / (1 - a z^-1) with |H(1)| and |H(-1)|
            // equal to the per-pass gains of the low and high decay times.
            auto low = std::pow(10.0f, -3 * length[l] / (decay * (float)rate));
            auto high = std::pow(10.0f, -3 * length[l] / (decayHigh * (float)rate));
            // Bass: a first-order low shelf with DC gain bass/low on top (1 when the multiplier is 1).
            auto bass = useShelf ? std::pow(10.0f, -3 * length[l] / (decayBass * (float)rate)) / low : 1.0f;
            if (freezeAmount > 0) {
                // Frozen: every band at RT60 100 s (near-lossless, still strictly decaying, so always stable; the
                // interpolation of the modulated read adds a little loss on top, so the tail holds for ~40 s).
                const auto hold = std::pow(10.0f, -3 * length[l] / (100.0f * (float)rate));
                low += freezeAmount * (hold - low); high += freezeAmount * (hold - high); bass += freezeAmount * (1 - bass);
            }
            pole[l] = (low - high) / (low + high);
            dcGain[l] = low * (1 - pole[l]);
            shelf[l] = bass - 1;
        }
    };
    configure();
    float deepestDuck = 0;
    for (int i = 0; i < frames; ++i) {
        smoothedSize = sizeCoefficient * smoothedSize + (1 - sizeCoefficient) * targetScale;
        const auto previousFreeze = freezeAmount;
        freezeAmount = freezeCoefficient * freezeAmount + (1 - freezeCoefficient) * freezeTarget;
        if (std::abs(freezeAmount - freezeTarget) < 1.e-4f) freezeAmount = freezeTarget;
        if ((i & 63) == 63 || (freezeAmount != previousFreeze && (i & 7) == 7)) configure();
        const auto dryL = audio.getSample(0, i), dryR = audio.getSample(1, i);
        const auto feed = 1 - freezeAmount;  // a frozen space takes no new sound
        predelay.push(dryL, dryR);
        auto inL = predelay.read(0, delaySamples) * feed, inR = predelay.read(1, delaySamples) * feed;
        predelay.advance();
        float earlyL = 0, earlyR = 0;
        if (earlyLevel > 0) {
            early.push(inL, inR);
            for (int k = 0; k < 8; ++k) {
                earlyL += earlyTaps[0][k].gain * early.read(0, earlyDelay[0][(size_t)k]);
                earlyR += earlyTaps[1][k].gain * early.read(1, earlyDelay[1][(size_t)k]);
            }
            early.advance();
        }
        for (int k = 0; k < 4; ++k) {
            inL = diffusers[0][(size_t)k].process(inL, diffusion);
            inR = diffusers[1][(size_t)k].process(inR, diffusion);
        }
        std::array<float, lines> y{};
        float wetL = 0, wetR = 0;
        for (size_t l = 0; l < (size_t)lines; ++l) {
            auto& line = network[l];
            const auto size = (int)line.buffer.size();
            const auto delay = juce::jlimit(2.0f, (float)size - 3, length[l] + depth * (float)std::sin(line.phase));
            line.phase += increment[l];
            if (line.phase > juce::MathConstants<double>::twoPi) line.phase -= juce::MathConstants<double>::twoPi;
            auto position = (float)line.write - delay;
            if (position < 0) position += (float)size;
            const auto index = (int)position;
            const auto fraction = position - (float)index;
            // 4-point Catmull-Rom: linear interpolation would low-pass every pass and
            // shorten the high-frequency decay (measured RT60 was ~10 % short).
            const auto at = [&](int k) { return line.buffer[(size_t)((index + k + size) % size)]; };
            const auto y0 = at(-1), y1 = at(0), y2 = at(1), y3 = at(2);
            const auto c1 = .5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2 * y2 - .5f * y3, c3 = .5f * (y3 - y0) + 1.5f * (y1 - y2);
            auto value = ((c3 * fraction + c2) * fraction + c1) * fraction + y1;
            if (shelf[l] != 0) {
                line.lowState += shelfCoefficient * (value - line.lowState);
                value += shelf[l] * line.lowState;
            }
            line.filterState = dcGain[l] * value + pole[l] * line.filterState;
            y[l] = line.filterState;
            wetL += leftTaps[l] * y[l]; wetR += rightTaps[l] * y[l];
        }
        hadamard(y);
        for (size_t l = 0; l < (size_t)lines; ++l) {
            auto& line = network[l];
            const auto input = (l % 2 == 0 ? inL : inR) * (l < 4 ? .35f : -.35f);
            line.buffer[(size_t)line.write] = y[l] + input;
            if (++line.write == (int)line.buffer.size()) line.write = 0;
        }
        wetL = wetL * .35355339f + earlyLevel * earlyL;
        wetR = wetR * .35355339f + earlyLevel * earlyR;
        const auto m = (wetL + wetR) * .5f, s = (wetL - wetR) * .5f * width;
        wetL = m + s; wetR = m - s;
        if (useLowCut) { wetL = lowCut.processSample(0, wetL); wetR = lowCut.processSample(1, wetR); }
        if (useHighCut) { wetL = highCut.processSample(0, wetL); wetR = highCut.processSample(1, wetR); }
        if (duckDepth > 0) {
            // The tail steps back while the dry signal plays and blooms in the gaps (as the delay's ducking).
            duckEnvelope = follow(duckEnvelope, std::max(std::abs(dryL), std::abs(dryR)), duckAttack, duckRelease);
            const auto duckDb = duckDepth * juce::jlimit(0.0f, 1.0f, (toDb(duckEnvelope) + 40) / 30);
            const auto gain = dbGain(-duckDb);
            wetL *= gain; wetR *= gain;
            deepestDuck = std::max(deepestDuck, duckDb);
        }
        audio.setSample(0, i, dryL + mix * (wetL - dryL));
        audio.setSample(1, i, dryR + mix * (wetR - dryR));
    }
    reduction[0] = deepestDuck;
    lowCut.snapToZero(); highCut.snapToZero();
    for (auto& line : network) {
        if (std::abs(line.filterState) < 1.e-15f) line.filterState = 0;
        if (std::abs(line.lowState) < 1.e-15f) line.lowState = 0;
    }
}

// ---------------- shared helpers for the effects below ----------------
namespace {
/** 4-point Catmull-Rom read `delay` samples behind `write` (delay >= 2). */
float readCubic(const std::vector<float>& buffer, int write, float delay) noexcept {
    const auto size = (int)buffer.size();
    auto position = (float)write - delay;
    while (position < 0) position += (float)size;
    const auto index = (int)position;
    const auto t = position - (float)index;
    const auto at = [&](int k) { return buffer[(size_t)((index + k + size) % size)]; };
    const auto y0 = at(-1), y1 = at(0), y2 = at(1), y3 = at(2);
    const auto c1 = .5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2 * y2 - .5f * y3, c3 = .5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}
constexpr float twoPi = juce::MathConstants<float>::twoPi;
}

// ---------------- delay ----------------
float DelayDSP::delayMs(const Values& p, double bpm) noexcept {
    if (p[dlSync] < .5f) return juce::jlimit(1.0f, 4000.0f, p[dlTime]);
    const auto index = juce::jlimit(0, 11, (int)std::lround(p[dlDivision]));
    return juce::jlimit(1.0f, 4000.0f, (float)(delayDivisions[index] * 60000.0 / std::max(20.0, bpm)));
}
void DelayDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    for (auto& line : lines) line.assign((size_t)samples(rate, 4005) + 8, 0.0f);
    const juce::dsp::ProcessSpec spec{rate, (juce::uint32)blockSize, 2};
    lowCut.prepare(spec); highCut.prepare(spec);
    lowCut.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    highCut.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    reset();
}
void DelayDSP::reset() noexcept {
    for (auto& line : lines) std::fill(line.begin(), line.end(), 0.0f);
    write = 0; smoothedSamples = -1; duckEnvelope = 0; phase = 0; reduction = {};
    lowCut.reset(); highCut.reset();
}
void DelayDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p, double bpm) noexcept {
    const auto target = delayMs(p, bpm) * .001f * (float)rate;
    if (smoothedSamples < 0) smoothedSamples = target;
    const auto glide = timeCoefficient(rate, 60);   // time changes glide like tape instead of clicking
    const auto feedback = p[dlFeedback] / 100, mix = p[dlMix], width = p[dlWidth];
    const bool pingPong = p[dlPingPong] >= .5f;
    lowCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[dlLowCut]));
    highCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[dlHighCut]));
    const bool useLowCut = p[dlLowCut] > 20.5f, useHighCut = p[dlHighCut] < 19999.5f;
    const auto depth = p[dlModDepth] * .003f * (float)rate;   // up to ±3 ms
    const auto increment = (double)twoPi * p[dlModRate] / rate;
    const auto duckAttack = timeCoefficient(rate, 5), duckRelease = timeCoefficient(rate, 250);
    const auto size = (int)lines[0].size();
    float deepestDuck = 0;
    for (int i = 0; i < frames; ++i) {
        smoothedSamples = glide * smoothedSamples + (1 - glide) * target;
        const auto delay = juce::jlimit(2.0f, (float)size - 3, smoothedSamples + depth * (float)std::sin(phase));
        phase += increment;
        if (phase > juce::MathConstants<double>::twoPi) phase -= juce::MathConstants<double>::twoPi;
        const auto dryL = audio.getSample(0, i), dryR = audio.getSample(1, i);
        auto echoL = readCubic(lines[0], write, delay), echoR = readCubic(lines[1], write, delay);
        // The filters sit in the loop, so every repeat (the first one included) is darker and thinner.
        if (useLowCut) { echoL = lowCut.processSample(0, echoL); echoR = lowCut.processSample(1, echoR); }
        if (useHighCut) { echoL = highCut.processSample(0, echoL); echoR = highCut.processSample(1, echoR); }
        if (pingPong) {
            lines[0][(size_t)write] = (dryL + dryR) * .5f + feedback * echoR;
            lines[1][(size_t)write] = feedback * echoL;
        } else {
            lines[0][(size_t)write] = dryL + feedback * echoL;
            lines[1][(size_t)write] = dryR + feedback * echoR;
        }
        if (++write == size) write = 0;
        // Ducking: no reduction below -40 dBFS input, the full amount from -10 dBFS up.
        duckEnvelope = follow(duckEnvelope, std::max(std::abs(dryL), std::abs(dryR)), duckAttack, duckRelease);
        const auto duckDb = p[dlDuck] * juce::jlimit(0.0f, 1.0f, (toDb(duckEnvelope) + 40) / 30);
        const auto wetGain = dbGain(-duckDb);
        deepestDuck = std::max(deepestDuck, duckDb);
        const auto m = (echoL + echoR) * .5f, s = (echoL - echoR) * .5f * width;
        audio.setSample(0, i, dryL + mix * ((m + s) * wetGain - dryL));
        audio.setSample(1, i, dryR + mix * ((m - s) * wetGain - dryR));
    }
    lowCut.snapToZero(); highCut.snapToZero();
    reduction = {deepestDuck, 0, 0, 0};
}

// ---------------- chorus / flanger / phaser ----------------
void ModulationDSP::prepare(double sampleRate, int) {
    rate = sampleRate;
    for (auto& line : lines) line.assign((size_t)samples(rate, 45) + 8, 0.0f);
    reset();
}
void ModulationDSP::reset() noexcept {
    for (auto& line : lines) std::fill(line.begin(), line.end(), 0.0f);
    write = 0; phase = 0; feedback = {}; allpass = {}; reduction = {};
}
void ModulationDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    constexpr int stageCounts[]{2, 4, 6, 8, 12};
    const auto mode = juce::jlimit(0, 2, (int)std::lround(p[mdMode]));
    const auto increment = (double)twoPi * p[mdRate] / rate;
    const auto depth = p[mdDepth], base = p[mdDelay], amount = p[mdFeedback] / 100, mix = p[mdMix];
    const auto stages = stageCounts[juce::jlimit(0, 4, (int)std::lround(p[mdStages]))];
    const auto voices = juce::jlimit(1, 4, (int)std::lround(p[mdVoices]));
    const auto spread = p[mdSpread] * juce::MathConstants<float>::pi / 180;
    const auto msToSamples = .001f * (float)rate;
    const auto size = (int)lines[0].size();
    for (int i = 0; i < frames; ++i) {
        for (int c = 0; c < 2; ++c) {
            const auto x = audio.getSample(c, i);
            const auto lfoPhase = (float)phase + (float)c * spread;
            float wet;
            if (mode == 2) {
                // Phaser: first-order allpasses whose break frequency sweeps 100 Hz .. 100 Hz * 2^(6 depth + 1).
                const auto sweep = .5f + .5f * std::sin(lfoPhase);
                const auto frequency = std::min(100.0f * std::exp2(1 + 6 * depth * sweep), (float)rate * .45f);
                const auto t = std::tan(juce::MathConstants<float>::pi * frequency / (float)rate);
                const auto a = (t - 1) / (t + 1);
                auto y = x + amount * feedback[(size_t)c];
                for (int k = 0; k < stages; ++k) {
                    auto& z = allpass[(size_t)c][(size_t)k];
                    const auto out = a * y + z;
                    z = y - a * out;
                    y = out;
                }
                feedback[(size_t)c] = y;
                wet = y;
            } else {
                float sum = 0;
                const int count = mode == 0 ? voices : 1;
                for (int v = 0; v < count; ++v) {
                    const auto sweep = .5f + .5f * std::sin(lfoPhase + twoPi * (float)v / (float)count);
                    // Chorus: base delay plus up to 8 ms of sweep. Flanger: 0.1 ms up to the base delay.
                    const auto ms = mode == 0 ? base + 8 * depth * sweep : .1f + (base - .1f) * depth * sweep;
                    sum += readCubic(lines[(size_t)c], write, juce::jlimit(2.0f, (float)size - 3, ms * msToSamples));
                }
                // 1/sqrt(N): the voices are decorrelated, so this keeps the chorus at the input's power.
                wet = sum / std::sqrt((float)count);
                lines[(size_t)c][(size_t)write] = x + amount * wet;
            }
            audio.setSample(c, i, x + mix * (wet - x));
        }
        if (++write == size) write = 0;
        phase += increment;
        if (phase > juce::MathConstants<double>::twoPi) phase -= juce::MathConstants<double>::twoPi;
    }
    for (auto& channel : allpass) for (auto& z : channel) if (std::abs(z) < 1.e-15f) z = 0;
}

// ---------------- utility ----------------
void UtilityDSP::prepare(double sampleRate, int) { rate = sampleRate; reset(); }
void UtilityDSP::reset() noexcept { dcInput = {}; dcOutput = {}; reduction = {}; }
void UtilityDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const auto gain = dbGain(p[utGain]);
    const auto pan = juce::jlimit(-1.0f, 1.0f, p[utPan] / 100);
    // Balance: the centre is unity on both sides; turning one way fades the other side out (cosine law).
    const auto left = gain * (pan > 0 ? std::cos(pan * juce::MathConstants<float>::halfPi) : 1.0f)
                           * (p[utInvertLeft] >= .5f ? -1.0f : 1.0f);
    const auto right = gain * (pan < 0 ? std::cos(-pan * juce::MathConstants<float>::halfPi) : 1.0f)
                            * (p[utInvertRight] >= .5f ? -1.0f : 1.0f);
    const auto routing = juce::jlimit(0, 4, (int)std::lround(p[utChannels]));
    const bool dc = p[utDcBlock] >= .5f;
    const auto pole = 1 - twoPi * 5 / (float)rate;   // one-pole DC blocker at 5 Hz
    for (int i = 0; i < frames; ++i) {
        auto l = audio.getSample(0, i), r = audio.getSample(1, i);
        switch (routing) {
            case 1: r = l; break;
            case 2: l = r; break;
            case 3: std::swap(l, r); break;
            case 4: l = r = (l + r) * .5f; break;
            default: break;
        }
        if (dc) {
            const auto yl = l - dcInput[0] + pole * dcOutput[0], yr = r - dcInput[1] + pole * dcOutput[1];
            dcInput = {l, r}; dcOutput = {yl, yr};
            l = yl; r = yr;
        }
        audio.setSample(0, i, l * left);
        audio.setSample(1, i, r * right);
    }
    for (auto& v : dcOutput) if (std::abs(v) < 1.e-15f) v = 0;
}

// ---------------- dynamic EQ ----------------
namespace {
struct SvfDesign { float a1, a2, a3, m0, m1, m2; };
// Andrew Simper, "Linear Trapezoidal Integrated SVF" (Cytomic, 2013): bell, low shelf, high shelf.
SvfDesign svfDesign(int type, float tanW, float q, float gainDb) noexcept {
    const auto A = std::pow(10.0f, gainDb / 40);
    float g = tanW, k, m0 = 1, m1, m2 = 0;
    if (type == 1) { g = tanW / std::sqrt(A); k = 1 / q; m1 = k * (A - 1); m2 = A * A - 1; }
    else if (type == 2) { g = tanW * std::sqrt(A); k = 1 / q; m0 = A * A; m1 = k * (1 - A) * A; m2 = 1 - A * A; }
    else { k = 1 / (q * A); m1 = k * (A * A - 1); }
    const auto a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
    return {a1, a2, a3, m0, m1, m2};
}
template <typename State>
void svfTick(State& s, float v0, const SvfDesign& d, float& v1, float& v2) noexcept {
    const auto v3 = v0 - s.ic2;
    v1 = d.a1 * s.ic1 + d.a2 * v3;
    v2 = s.ic2 + d.a2 * s.ic1 + d.a3 * v3;
    s.ic1 = 2 * v1 - s.ic1; s.ic2 = 2 * v2 - s.ic2;
}
}
float DynamicEqDSP::dynamicGainDb(float level, float threshold, float ratio, float range) noexcept {
    const auto amount = std::max(0.0f, level - threshold) * (1 - 1 / std::max(1.0f, ratio));
    return range < 0 ? std::max(range, -amount) : std::min(range, amount);
}
void DynamicEqDSP::prepare(double sampleRate, int) { rate = sampleRate; reset(); }
void DynamicEqDSP::reset() noexcept { programme = {}; detector = {}; envelope = {}; reduction = {}; upward = {}; }
void DynamicEqDSP::process(juce::AudioBuffer<float>& audio, const juce::AudioBuffer<float>& sidechain,
                           int frames, const Values& p) noexcept {
    const auto attack = timeCoefficient(rate, p[deqAttack]), release = timeCoefficient(rate, p[deqRelease]);
    const auto output = dbGain(p[deqOutput]);
    std::array<bool, deqBands> active{};
    std::array<int, deqBands> type{};
    std::array<float, deqBands> tanW{}, q{};
    std::array<SvfDesign, deqBands> detectorDesign{};
    for (int b = 0; b < deqBands; ++b) {
        const auto* band = p.data() + b * deqBandParameterCount;
        active[(size_t)b] = band[deqEnabled] >= .5f;
        type[(size_t)b] = juce::jlimit(0, 2, (int)std::lround(band[deqType]));
        tanW[(size_t)b] = std::tan(juce::MathConstants<float>::pi * juce::jlimit(20.0f, (float)rate * .45f, band[deqFrequency]) / (float)rate);
        q[(size_t)b] = band[deqQ];
        detectorDesign[(size_t)b] = svfDesign(0, tanW[(size_t)b], q[(size_t)b], 0);   // plain SVF, gain 0 dB
    }
    reduction = {}; upward = {};
    for (int i = 0; i < frames; ++i) {
        auto l = audio.getSample(0, i), r = audio.getSample(1, i);
        const std::array<float, 2> key{sidechain.getSample(0, i), sidechain.getSample(1, i)};
        for (int b = 0; b < deqBands; ++b) {
            if (!active[(size_t)b]) continue;
            const auto* band = p.data() + b * deqBandParameterCount;
            // Detector: the same band of the key (band-pass for a bell, low/high-pass for the shelves).
            float level = 0;
            const auto k = 1 / q[(size_t)b];
            for (int c = 0; c < 2; ++c) {
                float v1, v2;
                svfTick(detector[(size_t)b][(size_t)c], key[(size_t)c], detectorDesign[(size_t)b], v1, v2);
                const auto part = type[(size_t)b] == 1 ? v2 : type[(size_t)b] == 2 ? key[(size_t)c] - k * v1 - v2 : k * v1;
                level = std::max(level, std::abs(part));
            }
            envelope[(size_t)b] = follow(envelope[(size_t)b], level, attack, release);
            const auto dynamic = dynamicGainDb(toDb(envelope[(size_t)b]), band[deqThreshold], band[deqRatio], band[deqRange]);
            const auto design = svfDesign(type[(size_t)b], tanW[(size_t)b], q[(size_t)b], band[deqGain] + dynamic);
            float v1, v2;
            svfTick(programme[(size_t)b][0], l, design, v1, v2);
            l = design.m0 * l + design.m1 * v1 + design.m2 * v2;
            svfTick(programme[(size_t)b][1], r, design, v1, v2);
            r = design.m0 * r + design.m1 * v1 + design.m2 * v2;
            reduction[(size_t)b] = std::max(reduction[(size_t)b], -dynamic);
            upward[(size_t)b] = std::max(upward[(size_t)b], dynamic);
        }
        audio.setSample(0, i, l * output);
        audio.setSample(1, i, r * output);
    }
    for (auto& bands : {&programme, &detector})
        for (auto& band : *bands) for (auto& s : band) {
            if (std::abs(s.ic1) < 1.e-15f) s.ic1 = 0;
            if (std::abs(s.ic2) < 1.e-15f) s.ic2 = 0;
        }
}

// ---------------- convolution reverb ----------------
namespace {
/** xorshift32: a tiny seeded generator, so built-in rooms are identical on every machine. */
struct Noise {
    uint32_t state;
    float uniform() noexcept {
        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
        return (float)(state >> 8) * (1.0f / 16777216.0f) * 2 - 1;
    }
    float gaussianish() noexcept { return (uniform() + uniform() + uniform()) * .577f; }
};
}
juce::AudioBuffer<float> ConvolutionDSP::syntheticImpulse(int source, double sampleRate) {
    // RT60 (low band), high-band decay ratio, early-reflection spacing scale; source 4 is a plate (no reflections).
    struct Room { float rt, damping, spacing; };
    constexpr Room rooms[]{{.45f, .45f, .6f}, {1.4f, .5f, 1.4f}, {2.8f, .55f, 2.4f}, {2.0f, .8f, 0}};
    const auto room = rooms[juce::jlimit(1, 4, source) - 1];
    const auto frames = (int)std::lround(std::min(maximumSeconds, room.rt * 1.5 + .1) * sampleRate);
    juce::AudioBuffer<float> impulse(2, frames);
    impulse.clear();
    constexpr float reflectionMs[]{7, 11, 17, 23, 31, 41};
    const auto split = std::exp(-twoPi * 2000.0f / (float)sampleRate);   // one-pole split at 2 kHz
    for (int c = 0; c < 2; ++c) {
        Noise noise{0x9E3779B9u ^ (uint32_t)(source * 7919 + c * 104729)};
        auto* out = impulse.getWritePointer(c);
        const auto onset = room.spacing > 0 ? (int)(reflectionMs[0] * room.spacing * .001 * sampleRate) : 0;
        float low = 0;
        for (int i = onset; i < frames; ++i) {
            const auto t = (float)(i - onset) / (float)sampleRate;
            const auto n = noise.gaussianish();
            low = split * low + (1 - split) * n;
            const auto high = n - low;
            const auto fadeIn = std::min(1.0f, (float)(i - onset) / (float)(.002 * sampleRate));
            out[i] = fadeIn * (low * std::exp(-6.9078f * t / room.rt) + high * std::exp(-6.9078f * t / (room.rt * room.damping)));
        }
        if (room.spacing > 0)
            for (int k = 0; k < 6; ++k) {
                const auto at = (int)((reflectionMs[k] * room.spacing + (c ? 1.3f * (float)k : 0)) * .001 * sampleRate);
                if (at < frames) out[at] += (k % 2 ? -1.0f : 1.0f) * (.9f - .1f * (float)k) * 4;
            }
    }
    return impulse;
}
juce::String ConvolutionDSP::signature(const Values& p, int fileGeneration, double sampleRate) {
    const auto source = juce::jlimit(0, 4, (int)std::lround(p[cvSource]));
    return juce::String(source) + "/" + juce::String(source == 0 ? fileGeneration : 0) + "/" + juce::String(p[cvLength], 3)
        + "/" + juce::String(p[cvReverse] >= .5f ? 1 : 0) + "/" + juce::String(sampleRate, 1);
}
std::unique_ptr<ImpulseKernel> ConvolutionDSP::build(const Values& p, const juce::AudioBuffer<float>* file, double fileRate,
                                                     double sampleRate, const juce::String& signature) {
    auto kernel = std::make_unique<ImpulseKernel>();
    kernel->signature = signature;
    const auto source = juce::jlimit(0, 4, (int)std::lround(p[cvSource]));
    juce::AudioBuffer<float> impulse;
    if (source > 0) impulse = syntheticImpulse(source, sampleRate);
    else if (file && file->getNumSamples() > 0 && fileRate > 0) {
        // Resample the file to the processing rate with a zero-latency windowed sinc (32 taps, Hann window,
        // cutoff at the lower Nyquist so downsampling does not alias); mono files feed both sides.
        const auto ratio = fileRate / sampleRate;
        const auto frames = std::min((int)(maximumSeconds * sampleRate), (int)std::floor(file->getNumSamples() / ratio));
        impulse.setSize(2, std::max(1, frames));
        const auto cutoff = std::min(1.0, 1 / ratio);
        constexpr int half = 16;
        for (int c = 0; c < 2; ++c) {
            const auto* in = file->getReadPointer(std::min(c, file->getNumChannels() - 1));
            auto* out = impulse.getWritePointer(c);
            if (std::abs(ratio - 1) < 1.e-9) { juce::FloatVectorOperations::copy(out, in, frames); continue; }
            for (int n = 0; n < frames; ++n) {
                const auto t = n * ratio;
                const auto centre = (int)std::floor(t);
                double sum = 0;
                for (int k = centre - half + 1; k <= centre + half; ++k) {
                    if (k < 0 || k >= file->getNumSamples()) continue;
                    const auto x = t - k;
                    const auto window = .5 + .5 * std::cos(juce::MathConstants<double>::pi * x / half);
                    const auto arg = juce::MathConstants<double>::pi * cutoff * x;
                    sum += in[k] * window * cutoff * (std::abs(arg) < 1.e-9 ? 1.0 : std::sin(arg) / arg);
                }
                out[n] = (float)sum;
            }
        }
    } else return kernel;   // no impulse: silent wet signal
    // Trim to the requested length with a raised-cosine fade over the last fifth, then optionally reverse.
    const auto kept = std::max(partition, (int)std::lround(impulse.getNumSamples() * juce::jlimit(.1f, 1.0f, p[cvLength] / 100)));
    const auto fade = std::max(1, kept / 5);
    for (int c = 0; c < 2; ++c) {
        auto* h = impulse.getWritePointer(c);
        for (int i = std::min(kept, impulse.getNumSamples()) - fade; i < std::min(kept, impulse.getNumSamples()); ++i)
            h[i] *= .5f + .5f * std::cos(juce::MathConstants<float>::pi * (float)(i - (kept - fade)) / (float)fade);
    }
    const auto length = std::min(kept, impulse.getNumSamples());
    if (p[cvReverse] >= .5f) for (int c = 0; c < 2; ++c) std::reverse(impulse.getWritePointer(c), impulse.getWritePointer(c) + length);
    // Unit energy (mean over the two sides): white input comes out at the same RMS before the wet gain.
    double energy = 0;
    for (int c = 0; c < 2; ++c) for (int i = 0; i < length; ++i) energy += (double)impulse.getSample(c, i) * impulse.getSample(c, i);
    const auto scale = energy > 1.e-20 ? (float)(1 / std::sqrt(energy / 2)) : 0.0f;
    kernel->seconds = length / sampleRate;
    kernel->partitions = (length + partition - 1) / partition;
    juce::dsp::FFT transform(9);
    std::vector<float> work(4 * partition);
    for (int c = 0; c < 2; ++c) {
        auto& spectra = kernel->spectra[(size_t)c];
        spectra.assign((size_t)kernel->partitions * 2 * (partition + 1), 0.0f);
        for (int k = 0; k < kernel->partitions; ++k) {
            std::fill(work.begin(), work.end(), 0.0f);
            for (int i = 0; i < partition && k * partition + i < length; ++i) work[(size_t)i] = impulse.getSample(c, k * partition + i) * scale;
            transform.performRealOnlyForwardTransform(work.data(), true);
            std::copy_n(work.data(), 2 * (partition + 1), spectra.data() + (size_t)k * 2 * (partition + 1));
        }
    }
    kernel->envelopeDb.assign(200, -120.0f);
    float loudest = 1.e-12f;
    for (int slice = 0; slice < 200; ++slice) {
        const auto from = slice * length / 200, to = std::max(from + 1, (slice + 1) * length / 200);
        float peak = 0;
        for (int c = 0; c < 2; ++c) for (int i = from; i < std::min(to, length); ++i) peak = std::max(peak, std::abs(impulse.getSample(c, i)));
        kernel->envelopeDb[(size_t)slice] = peak; loudest = std::max(loudest, peak);
    }
    for (auto& v : kernel->envelopeDb) v = std::max(-120.0f, toDb(v / loudest));
    return kernel;
}
void ConvolutionDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    maximumPartitions = (int)std::ceil(maximumSeconds * rate / partition);
    for (int c = 0; c < 2; ++c) {
        history[(size_t)c].assign(2 * partition, 0.0f);
        output[(size_t)c].assign(partition, 0.0f);
        fdl[(size_t)c].assign((size_t)maximumPartitions * 2 * (partition + 1), 0.0f);
    }
    scratch.assign(4 * partition, 0.0f);
    predelay.prepare(samples(rate, 250)); dryDelay.prepare(partition);
    const juce::dsp::ProcessSpec spec{rate, (juce::uint32)blockSize, 2};
    lowCut.prepare(spec); highCut.prepare(spec);
    lowCut.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    highCut.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    reset();
}
void ConvolutionDSP::reset() noexcept {
    for (auto* channels : {&history, &output, &fdl}) for (auto& v : *channels) std::fill(v.begin(), v.end(), 0.0f);
    fill = fdlPosition = 0;
    predelay.reset(); dryDelay.reset(); lowCut.reset(); highCut.reset(); reduction = {};
}
void ConvolutionDSP::offer(std::unique_ptr<ImpulseKernel> kernel) noexcept {
    delete incoming.exchange(kernel.release());   // a kernel the audio thread never took
}
std::unique_ptr<ImpulseKernel> ConvolutionDSP::takeRetired() noexcept {
    return std::unique_ptr<ImpulseKernel>(retired.exchange(nullptr));
}
juce::String ConvolutionDSP::pendingOrActiveSignature() const noexcept {
    // Only meaningful where no other thread swaps kernels (the fixture, or the host's message thread before audio runs).
    return current ? current->signature : juce::String();
}
void ConvolutionDSP::runPartition(int c) noexcept {
    // Overlap-save: FFT of [previous | current] partition, push into the frequency-domain delay line,
    // multiply-accumulate against every kernel partition, inverse FFT, keep the last half.
    auto& h = history[(size_t)c];
    std::copy(h.begin(), h.end(), scratch.begin());
    std::fill(scratch.begin() + 2 * partition, scratch.end(), 0.0f);
    fft.performRealOnlyForwardTransform(scratch.data(), true);
    const auto bins = 2 * (partition + 1);
    auto* line = fdl[(size_t)c].data();
    std::copy_n(scratch.data(), bins, line + (size_t)fdlPosition * bins);
    std::fill(scratch.begin(), scratch.end(), 0.0f);
    const auto& k = *current;
    const auto* spectra = k.spectra[(size_t)c].data();
    for (int part = 0; part < std::min(k.partitions, maximumPartitions); ++part) {
        auto slot = fdlPosition - part;
        if (slot < 0) slot += maximumPartitions;
        const auto* x = line + (size_t)slot * bins;
        const auto* y = spectra + (size_t)part * bins;
        for (int b = 0; b < bins; b += 2) {
            scratch[(size_t)b] += x[b] * y[b] - x[b + 1] * y[b + 1];
            scratch[(size_t)b + 1] += x[b] * y[b + 1] + x[b + 1] * y[b];
        }
    }
    fft.performRealOnlyInverseTransform(scratch.data());
    std::copy_n(scratch.data() + partition, partition, output[(size_t)c].data());
    std::copy_n(h.data() + partition, partition, h.data());
}
void ConvolutionDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    if (offlineBuilds) {
        const auto wanted = signature(p, 0, rate);
        if ((int)std::lround(p[cvSource]) > 0 && (!current || current->signature != wanted)) {
            auto* previous = current.release();
            current = build(p, nullptr, 0, rate, wanted);
            delete previous;
        }
    }
    if (auto* next = incoming.exchange(nullptr)) {
        delete retired.exchange(current.release());   // normally empty: the message thread frees retirees promptly
        current.reset(next);
    }
    const auto delaySamples = samples(rate, p[cvPredelay]);
    lowCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[cvLowCut]));
    highCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[cvHighCut]));
    const bool useLowCut = p[cvLowCut] > 20.5f, useHighCut = p[cvHighCut] < 19999.5f;
    const bool active = current && current->partitions > 0;
    const auto gain = dbGain(p[cvGain]), mix = p[cvMix], width = p[cvWidth];
    for (int i = 0; i < frames; ++i) {
        const auto dryL = audio.getSample(0, i), dryR = audio.getSample(1, i);
        predelay.push(dryL, dryR);
        dryDelay.push(dryL, dryR);
        float wetL = 0, wetR = 0;
        for (int c = 0; c < 2; ++c) {
            history[(size_t)c][(size_t)(partition + fill)] = predelay.read(c, delaySamples);
            (c ? wetR : wetL) = active ? output[(size_t)c][(size_t)fill] : 0.0f;
        }
        if (++fill == partition) {
            fill = 0;
            if (active) {
                runPartition(0); runPartition(1);
                if (++fdlPosition == maximumPartitions) fdlPosition = 0;
            } else for (int c = 0; c < 2; ++c) std::copy_n(history[(size_t)c].data() + partition, partition, history[(size_t)c].data());
        }
        predelay.advance();
        const auto m = (wetL + wetR) * .5f, s = (wetL - wetR) * .5f * width;
        wetL = (m + s) * gain; wetR = (m - s) * gain;
        if (useLowCut) { wetL = lowCut.processSample(0, wetL); wetR = lowCut.processSample(1, wetR); }
        if (useHighCut) { wetL = highCut.processSample(0, wetL); wetR = highCut.processSample(1, wetR); }
        // The dry path waits the same partition the wet path needs, so the mix stays phase-aligned.
        const auto alignedL = dryDelay.read(0, partition), alignedR = dryDelay.read(1, partition);
        dryDelay.advance();
        audio.setSample(0, i, alignedL + mix * (wetL - alignedL));
        audio.setSample(1, i, alignedR + mix * (wetR - alignedR));
    }
    lowCut.snapToZero(); highCut.snapToZero();
}

// ---------------- biquad (RBJ cookbook) ----------------
void Biquad::design(Type type, double sampleRate, double frequency, double q, double gainDb) noexcept {
    const auto w = juce::MathConstants<double>::twoPi * juce::jlimit(5.0, sampleRate * .49, frequency) / sampleRate;
    const auto cosine = std::cos(w), alpha = std::sin(w) / (2 * q), A = std::pow(10.0, gainDb / 40);
    const auto beta = 2 * std::sqrt(A) * alpha;
    double n0, n1, n2, d0, d1, d2;
    switch (type) {
        case lowPass: n0 = (1 - cosine) / 2; n1 = 1 - cosine; n2 = n0; d0 = 1 + alpha; d1 = -2 * cosine; d2 = 1 - alpha; break;
        case highPass: n0 = (1 + cosine) / 2; n1 = -(1 + cosine); n2 = n0; d0 = 1 + alpha; d1 = -2 * cosine; d2 = 1 - alpha; break;
        case peak: n0 = 1 + alpha * A; n1 = -2 * cosine; n2 = 1 - alpha * A; d0 = 1 + alpha / A; d1 = -2 * cosine; d2 = 1 - alpha / A; break;
        case lowShelf:
            n0 = A * ((A + 1) - (A - 1) * cosine + beta); n1 = 2 * A * ((A - 1) - (A + 1) * cosine); n2 = A * ((A + 1) - (A - 1) * cosine - beta);
            d0 = (A + 1) + (A - 1) * cosine + beta; d1 = -2 * ((A - 1) + (A + 1) * cosine); d2 = (A + 1) + (A - 1) * cosine - beta; break;
        default:
            n0 = A * ((A + 1) + (A - 1) * cosine + beta); n1 = -2 * A * ((A - 1) + (A + 1) * cosine); n2 = A * ((A + 1) + (A - 1) * cosine - beta);
            d0 = (A + 1) - (A - 1) * cosine + beta; d1 = 2 * ((A - 1) - (A + 1) * cosine); d2 = (A + 1) - (A - 1) * cosine - beta; break;
    }
    b0 = (float)(n0 / d0); b1 = (float)(n1 / d0); b2 = (float)(n2 / d0); a1 = (float)(d1 / d0); a2 = (float)(d2 / d0);
}

// ---------------- guitar amp ----------------
namespace {
float tube(float x) noexcept { return x >= 0 ? std::tanh(x) : std::tanh(1.4f * x) / 1.4f; }   // asymmetric triode-like stage
}
AmpDSP::AmpDSP() : oversampling(2, 1, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true) {}
void AmpDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    oversampling.initProcessing((size_t)blockSize);
    dry.setSize(2, blockSize);
    dryDelay.prepare(latency() + 1);
    reset();
}
void AmpDSP::reset() noexcept {
    oversampling.reset(); dryDelay.reset();
    for (auto* f : {&tight, &interstage, &fizz, &bass, &mid, &treble, &presence}) f->reset();
    for (auto& f : cabinet) f.reset();
    reduction = {};
}
int AmpDSP::latency() const noexcept { return (int)std::lround(oversampling.getLatencyInSamples()); }
void AmpDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const auto model = juce::jlimit(0, 2, (int)std::lround(p[ampModel]));
    const auto cab = juce::jlimit(0, 3, (int)std::lround(p[ampCabinet]));
    const auto inputGain = dbGain(p[ampGain]), output = dbGain(p[ampOutput]), mix = p[ampMix];
    const auto high = rate * 2;
    tight.design(Biquad::highPass, rate, model == 2 ? 140 : model == 1 ? 100 : 60, .7);
    interstage.design(Biquad::highPass, high, 120, .7);
    fizz.design(Biquad::lowPass, high, model == 2 ? 6500 : 9000, .7);
    bass.design(Biquad::lowShelf, rate, 120, .7, p[ampBass]);
    mid.design(Biquad::peak, rate, 750, .7, p[ampMid]);
    treble.design(Biquad::highShelf, rate, 3200, .7, p[ampTreble]);
    presence.design(Biquad::highShelf, rate, 5000, .7, p[ampPresence]);
    // Speaker cabinets: low cut, cone resonance / upper-mid peak, then a steep top-end roll-off.
    struct Section { Biquad::Type type; double frequency, q, gain; };
    constexpr Section cabinets[3][4]{
        {{Biquad::highPass, 90, .7, 0}, {Biquad::peak, 1800, 1, 3}, {Biquad::lowPass, 5500, .7, 0}, {Biquad::lowPass, 7000, .6, 0}},
        {{Biquad::highPass, 80, .7, 0}, {Biquad::peak, 2200, 1.2, 4}, {Biquad::lowPass, 5000, .7, 0}, {Biquad::lowPass, 6000, .6, 0}},
        {{Biquad::highPass, 70, 1.1, 0}, {Biquad::peak, 2500, 1.5, 5}, {Biquad::lowPass, 4500, .8, 0}, {Biquad::lowPass, 5000, .6, 0}}};
    if (cab > 0) for (size_t k = 0; k < 4; ++k) {
        const auto& section = cabinets[cab - 1][k];
        cabinet[k].design(section.type, rate, section.frequency, section.q, section.gain);
    }
    for (int c = 0; c < 2; ++c) {
        dry.copyFrom(c, 0, audio, c, 0, frames);
        auto* x = audio.getWritePointer(c);
        for (int i = 0; i < frames; ++i) x[i] = tight.process(c, x[i] * inputGain);
    }
    auto block = juce::dsp::AudioBlock<float>(audio).getSubBlock(0, (size_t)frames);
    auto up = oversampling.processSamplesUp(block);
    for (size_t c = 0; c < up.getNumChannels(); ++c) {
        auto* x = up.getChannelPointer(c);
        for (size_t i = 0; i < up.getNumSamples(); ++i) {
            auto v = x[i];
            if (model == 0) v = 1.5f * std::tanh(v / 1.5f);
            else {
                v = tube(v);
                v = tube(2.2f * interstage.process((int)c, v));
                if (model == 2) v = tube(3.0f * v);
                v = fizz.process((int)c, v);
            }
            x[i] = v;
        }
    }
    oversampling.processSamplesDown(block);
    const auto delay = latency();
    for (int i = 0; i < frames; ++i) {
        dryDelay.push(dry.getSample(0, i), dry.getSample(1, i));
        for (int c = 0; c < 2; ++c) {
            auto v = treble.process(c, mid.process(c, bass.process(c, audio.getSample(c, i))));
            v = presence.process(c, std::tanh(1.2f * v) / 1.2f);   // power amp
            if (cab > 0) for (auto& section : cabinet) v = section.process(c, v);
            const auto original = dryDelay.read(c, delay);
            audio.setSample(c, i, original + mix * (v * output - original));
        }
        dryDelay.advance();
    }
}

// ---------------- tape / vinyl ----------------
void TapeDSP::prepare(double sampleRate, int) {
    rate = sampleRate;
    for (auto& line : lines) line.assign((size_t)samples(rate, 6) + 8, 0.0f);
    dryDelay.prepare(latency() + 1);
    reset();
}
void TapeDSP::reset() noexcept {
    for (auto& line : lines) std::fill(line.begin(), line.end(), 0.0f);
    write = 0; wowPhase = flutterPhase = 0; seededWith = 0xffffffffu;
    rumble = crackle = crackleHighpass = crackleInput = 0;
    dryDelay.reset();
    for (auto* f : {&headBump, &rolloff, &rolloff2, &wearLow, &wearHigh, &hiss}) f->reset();
    reduction = {};
}
int TapeDSP::latency() const noexcept { return samples(rate, 3); }   // centre of the wow/flutter delay
void TapeDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const auto seed = (uint32_t)juce::jlimit(0, 999, (int)std::lround(p[tpSeed]));
    if (seed != seededWith) { seededWith = seed; noiseState = 0x2545F491u ^ (seed * 2654435761u); if (!noiseState) noiseState = 1; }
    Noise noise{noiseState};
    const bool vinyl = p[tpMode] >= .5f;
    const auto speed = juce::jlimit(0, 2, (int)std::lround(p[tpSpeed]));
    const auto wear = p[tpWear];
    constexpr double bumpHz[]{50, 70, 100}, topHz[]{9000, 15000, 20000};
    headBump.design(Biquad::peak, rate, bumpHz[speed], 1.2, vinyl ? 0 : 2.5);
    rolloff.design(Biquad::lowPass, rate, topHz[speed] * (1 - .6 * wear), .7);
    rolloff2.design(Biquad::lowPass, rate, topHz[speed] * (1 - .6 * wear), .55);
    wearLow.design(Biquad::highPass, rate, 25 + 120 * wear, .7);
    wearHigh.design(Biquad::lowPass, rate, 18000 - 12000 * wear, .7);
    hiss.design(Biquad::highPass, rate, 300, .7);
    const auto drive = dbGain(vinyl ? p[tpDrive] * .5f : p[tpDrive]), bias = .1f, tb = std::tanh(bias);
    const auto norm = 1 / (drive * (1 - tb * tb));
    const auto noiseLevel = dbGain(p[tpNoise]), output = dbGain(p[tpOutput]), mix = p[tpMix];
    const auto wowDepth = p[tpWow] * .0015f * (float)rate, flutterDepth = p[tpFlutter] * .00012f * (float)rate;
    const auto wowStep = (double)twoPi * .55 / rate, flutterStep = (double)twoPi * 7.1 / rate;
    const auto rumbleCoefficient = std::exp(-twoPi * 15.0f / (float)rate);
    const auto clickChance = p[tpCrackle] * 40.0f / (float)rate;              // Poisson rate up to 40 clicks/s
    const auto clickLevel = dbGain(p[tpNoise] + 30), clickDecay = std::exp(-1.0f / (float)(.0007 * rate));
    const auto base = (float)latency();
    const auto size = (int)lines[0].size();
    for (int i = 0; i < frames; ++i) {
        const auto dryL = audio.getSample(0, i), dryR = audio.getSample(1, i);
        dryDelay.push(dryL, dryR);
        lines[0][(size_t)write] = dryL; lines[1][(size_t)write] = dryR;
        const auto delay = base + wowDepth * (float)std::sin(wowPhase) + flutterDepth * (float)std::sin(flutterPhase);
        wowPhase += wowStep; flutterPhase += flutterStep;
        if (wowPhase > juce::MathConstants<double>::twoPi) wowPhase -= juce::MathConstants<double>::twoPi;
        if (flutterPhase > juce::MathConstants<double>::twoPi) flutterPhase -= juce::MathConstants<double>::twoPi;
        // Shared (mono) vinyl noises: rumble and crackle.
        float shared = 0;
        if (vinyl) {
            rumble = rumbleCoefficient * rumble + (1 - rumbleCoefficient) * noise.uniform();
            if ((noise.uniform() * .5f + .5f) < clickChance) {
                const auto u = noise.uniform() * .5f + .5f;
                crackleInput = (noise.uniform() > 0 ? 1.0f : -1.0f) * clickLevel * u * u * u;
            }
            crackle = clickDecay * crackle + crackleInput; crackleInput = 0;
            const auto clicked = crackle - crackleHighpass;   // first difference: a sharp, bright click
            crackleHighpass = crackle;
            shared = rumble * noiseLevel * 40 + clicked;
        }
        for (int c = 0; c < 2; ++c) {
            auto v = readCubic(lines[(size_t)c], write + 1, juce::jlimit(2.0f, (float)size - 3, delay + 1));
            v = (std::tanh(drive * v + bias) - tb) * norm;
            if (vinyl) v = wearHigh.process(c, wearLow.process(c, v));
            else v = rolloff2.process(c, rolloff.process(c, headBump.process(c, v)));
            v += hiss.process(c, noise.gaussianish() * noiseLevel) + shared;
            const auto original = dryDelay.read(c, (int)base);
            audio.setSample(c, i, original + mix * (v * output - original));
        }
        dryDelay.advance();
        if (++write == size) write = 0;
    }
    noiseState = noise.state;
}

// ---------------- LFO shared by the auto filter and tremolo ----------------
float lfoValue(int shape, double phase, uint32_t cycleSeed) noexcept {
    const auto cycle = std::floor(phase);
    const auto t = (float)(phase - cycle);
    switch (shape) {
        case 1: return 1 - 4 * std::abs(t - .5f);                                     // triangle, -1 at the cycle start
        case 2: return std::tanh(8 * std::sin(twoPi * t)) / std::tanh(8.0f);          // square with 8x-softened edges
        case 3: {                                                                      // seeded sample-and-hold
            auto h = (uint32_t)(int64_t)cycle * 2654435761u ^ cycleSeed;
            h ^= h << 13; h ^= h >> 17; h ^= h << 5;
            return (float)(h >> 8) * (1.0f / 16777216.0f) * 2 - 1;
        }
        default: return std::sin(twoPi * t);
    }
}
namespace {
double cyclesPerSecond(bool sync, float rateHz, float division, double bpm) noexcept {
    if (!sync) return rateHz;
    return std::max(20.0, bpm) / 60.0 / delayDivisions[juce::jlimit(0, 11, (int)std::lround(division))];
}
}

// ---------------- auto filter ----------------
void AutoFilterDSP::prepare(double sampleRate, int) { rate = sampleRate; reset(); }
void AutoFilterDSP::reset() noexcept { phase = 0; ic1 = {}; ic2 = {}; envelope = 0; reduction = {}; upward = {}; }
void AutoFilterDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p, double bpm) noexcept {
    const auto type = juce::jlimit(0, 3, (int)std::lround(p[afType]));
    const auto shape = juce::jlimit(0, 3, (int)std::lround(p[afShape]));
    const auto step = cyclesPerSecond(p[afSync] >= .5f, p[afRate], p[afDivision], bpm) / rate;
    const auto k = 1 / std::max(.1f, p[afResonance]);
    const auto drive = dbGain(p[afDrive]);
    const auto attack = timeCoefficient(rate, p[afAttack]), release = timeCoefficient(rate, p[afRelease]);
    const auto spread = p[afSpread] / 360.0f, mix = p[afMix];
    const auto top = (float)rate * .45f;
    float octavesNow = 0;
    for (int i = 0; i < frames; ++i) {
        const std::array<float, 2> x{audio.getSample(0, i), audio.getSample(1, i)};
        envelope = follow(envelope, std::max(std::abs(x[0]), std::abs(x[1])), attack, release);
        const auto envelopeAmount = juce::jlimit(0.0f, 1.0f, (toDb(envelope) + 60) / 60);   // 0 at -60 dBFS, 1 at 0 dBFS
        for (int c = 0; c < 2; ++c) {
            const auto octaves = p[afDepth] * lfoValue(shape, phase + c * spread, 0x51F0u) + p[afEnvelope] * envelopeAmount;
            if (c == 0) octavesNow = octaves;
            const auto cutoff = juce::jlimit(20.0f, top, p[afCutoff] * std::exp2(octaves));
            const auto g = std::tan(juce::MathConstants<float>::pi * cutoff / (float)rate);
            const auto a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
            const auto v0 = p[afDrive] > 0 ? std::tanh(drive * x[(size_t)c]) / drive : x[(size_t)c];
            const auto v3 = v0 - ic2[(size_t)c];
            const auto v1 = a1 * ic1[(size_t)c] + a2 * v3, v2 = ic2[(size_t)c] + a2 * ic1[(size_t)c] + a3 * v3;
            ic1[(size_t)c] = 2 * v1 - ic1[(size_t)c]; ic2[(size_t)c] = 2 * v2 - ic2[(size_t)c];
            const auto y = type == 0 ? v2 : type == 1 ? v0 - k * v1 - v2 : type == 2 ? k * v1 : v0 - k * v1;
            audio.setSample(c, i, x[(size_t)c] + mix * (y - x[(size_t)c]));
        }
        phase += step;
    }
    for (auto* state : {&ic1, &ic2}) for (auto& v : *state) if (std::abs(v) < 1.e-15f) v = 0;
    upward = {octavesNow, 0, 0, 0};
}

// ---------------- tremolo / auto-pan ----------------
void TremoloDSP::prepare(double sampleRate, int) { rate = sampleRate; reset(); }
void TremoloDSP::reset() noexcept { phase = 0; reduction = {}; }
void TremoloDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p, double bpm) noexcept {
    const bool pan = p[trmMode] >= .5f;
    const auto shape = juce::jlimit(0, 2, (int)std::lround(p[trmShape]));
    const auto step = cyclesPerSecond(p[trmSync] >= .5f, p[trmRate], p[trmDivision], bpm) / rate;
    const auto depth = p[trmDepth], spread = p[trmSpread] / 360.0f;
    float deepest = 0;
    for (int i = 0; i < frames; ++i) {
        if (pan) {
            const auto position = depth * lfoValue(shape, phase, 0);
            const auto left = position > 0 ? std::cos(position * juce::MathConstants<float>::halfPi) : 1.0f;
            const auto right = position < 0 ? std::cos(-position * juce::MathConstants<float>::halfPi) : 1.0f;
            audio.setSample(0, i, audio.getSample(0, i) * left);
            audio.setSample(1, i, audio.getSample(1, i) * right);
            deepest = std::max(deepest, -toDb(std::min(left, right)));
        } else for (int c = 0; c < 2; ++c) {
            const auto gain = 1 - depth * (1 + lfoValue(shape, phase + c * spread, 0)) * .5f;
            audio.setSample(c, i, audio.getSample(c, i) * gain);
            deepest = std::max(deepest, -toDb(gain));
        }
        phase += step;
    }
    reduction = {std::min(120.0f, deepest), 0, 0, 0};
}

// ---------------- lo-fi ----------------
void LofiDSP::prepare(double sampleRate, int) { rate = sampleRate; reset(); }
void LofiDSP::reset() noexcept { holdPhase = 1; held = {}; antiAlias.reset(); antiAlias2.reset(); reduction = {}; }
void LofiDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const auto target = std::min((double)p[lfRate], rate);
    const auto step = target / rate;
    const bool filtered = p[lfAntiAlias] >= .5f && target < rate * .9;
    if (filtered) {
        antiAlias.design(Biquad::lowPass, rate, std::min(target * .45, rate * .45), .54);
        antiAlias2.design(Biquad::lowPass, rate, std::min(target * .45, rate * .45), 1.31);   // 4th-order Butterworth pair
    }
    const auto steps = std::exp2(std::max(0.0f, p[lfBits] - 1));
    const bool quantise = p[lfBits] < 23.99f;
    const auto drive = dbGain(p[lfDrive]), output = dbGain(p[lfOutput]), mix = p[lfMix];
    for (int i = 0; i < frames; ++i) {
        std::array<float, 2> x{audio.getSample(0, i), audio.getSample(1, i)}, v = x;
        for (int c = 0; c < 2; ++c) {
            if (p[lfDrive] > 0) v[(size_t)c] = std::tanh(drive * v[(size_t)c]) / drive;
            if (filtered) v[(size_t)c] = antiAlias2.process(c, antiAlias.process(c, v[(size_t)c]));
        }
        holdPhase += step;
        if (holdPhase >= 1) { holdPhase -= 1; held = v; }
        for (int c = 0; c < 2; ++c) {
            auto y = target < rate ? held[(size_t)c] : v[(size_t)c];
            if (quantise) y = juce::jlimit(-1.0f, 1.0f, std::round(y * steps) / steps);
            // (1 - mix) x + mix y: exact at both ends, so mix 1 keeps the held values bit-identical.
            audio.setSample(c, i, (1 - mix) * x[(size_t)c] + mix * (y * output));
        }
    }
}
}
