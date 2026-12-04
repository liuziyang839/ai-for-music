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
constexpr float maximumScale = 1.65f, maximumModulationMs = .4f, diffusion = .6f;
constexpr float leftTaps[ReverbDSP::lines]{1, -1, 1, -1, 1, -1, 1, -1};
constexpr float rightTaps[ReverbDSP::lines]{1, 1, -1, -1, 1, 1, -1, -1};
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
        line.write = 0; line.filterState = 0; line.phase = l * .7;
    }
    for (auto& channel : diffusers) for (auto& a : channel) { std::fill(a.buffer.begin(), a.buffer.end(), 0.0f); a.position = 0; }
    predelay.reset(); lowCut.reset(); highCut.reset();
    smoothedSize = -1; reduction = {};
}
void ReverbDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    if (smoothedSize < 0) smoothedSize = p[rvSize];
    const auto sizeCoefficient = timeCoefficient(rate, 80);
    const auto decay = std::max(.05f, p[rvDecay]);
    const auto decayHigh = std::max(.05f, decay * (1 - .92f * p[rvDamping]));
    const auto depth = p[rvModulation] * maximumModulationMs * .001f * (float)rate;
    const auto delaySamples = samples(rate, p[rvPredelay]);
    lowCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[rvLowCut]));
    highCut.setCutoffFrequency(juce::jlimit(20.0f, (float)rate * .45f, p[rvHighCut]));
    const bool useLowCut = p[rvLowCut] > 20.5f, useHighCut = p[rvHighCut] < 19999.5f;
    const auto mix = p[rvMix], width = p[rvWidth];
    std::array<float, lines> length{}, dcGain{}, pole{}, increment{};
    for (size_t l = 0; l < (size_t)lines; ++l) increment[l] = (float)(juce::MathConstants<double>::twoPi * (.31 + .11 * l) / rate);
    auto configure = [&] {
        const auto scale = sizeScale(smoothedSize);
        for (size_t l = 0; l < (size_t)lines; ++l) {
            length[l] = lineMs[l] * scale * .001f * (float)rate;
            // One-pole absorption H(z) = b / (1 - a z^-1) with |H(1)| and |H(-1)|
            // equal to the per-pass gains of the low and high decay times.
            const auto low = std::pow(10.0f, -3 * length[l] / (decay * (float)rate));
            const auto high = std::pow(10.0f, -3 * length[l] / (decayHigh * (float)rate));
            pole[l] = (low - high) / (low + high);
            dcGain[l] = low * (1 - pole[l]);
        }
    };
    configure();
    for (int i = 0; i < frames; ++i) {
        smoothedSize = sizeCoefficient * smoothedSize + (1 - sizeCoefficient) * p[rvSize];
        if ((i & 63) == 63) configure();
        const auto dryL = audio.getSample(0, i), dryR = audio.getSample(1, i);
        predelay.push(dryL, dryR);
        auto inL = predelay.read(0, delaySamples), inR = predelay.read(1, delaySamples);
        predelay.advance();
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
            const auto value = ((c3 * fraction + c2) * fraction + c1) * fraction + y1;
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
        wetL *= .35355339f; wetR *= .35355339f;
        const auto m = (wetL + wetR) * .5f, s = (wetL - wetR) * .5f * width;
        wetL = m + s; wetR = m - s;
        if (useLowCut) { wetL = lowCut.processSample(0, wetL); wetR = lowCut.processSample(1, wetR); }
        if (useHighCut) { wetL = highCut.processSample(0, wetL); wetR = highCut.processSample(1, wetR); }
        audio.setSample(0, i, dryL + mix * (wetL - dryL));
        audio.setSample(1, i, dryR + mix * (wetR - dryR));
    }
    lowCut.snapToZero(); highCut.snapToZero();
    for (auto& line : network) if (std::abs(line.filterState) < 1.e-15f) line.filterState = 0;
}
}
