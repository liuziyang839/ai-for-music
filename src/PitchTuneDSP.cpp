#include "PitchTuneDSP.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>

namespace afm::pitchTune {
namespace {
constexpr const char* notes[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
constexpr const char* scaleNames[] = {"chromatic", "major", "minor", "harmonic_minor", "melodic_minor", "dorian",
    "phrygian", "lydian", "mixolydian", "locrian", "major_pentatonic", "minor_pentatonic", "custom"};
constexpr uint16_t scaleMasks[] = {0xfff, 0xab5, 0x5ad, 0x9ad, 0xaad, 0x6ad, 0x5ab,
    0xad5, 0x6b5, 0x56b, 0x295, 0x4a9, 0};
constexpr std::array table{
    Spec{"scaleSource", "音阶来源", 0, 3, 0, 1, "", "fixed|project|chords|midi"},
    Spec{"root", "根音", 0, 11, 0, 1, "", "C|C#|D|D#|E|F|F#|G|G#|A|A#|B"},
    Spec{"scale", "音阶", 0, 12, 0, 1, "", "chromatic|major|minor|harmonic_minor|melodic_minor|dorian|phrygian|lydian|mixolydian|locrian|major_pentatonic|minor_pentatonic|custom"},
    Spec{"chordScale", "加入调内音", 0, 1, 0, 1, "", "off|on"},
    Spec{"retuneMs", "修正速度", 0, 400, 25, 0, "ms"},
    Spec{"humanize", "长音自然化", 0, 100, 0, 0, "%"},
    Spec{"flexCents", "容差", 0, 100, 0, 0, "cent"},
    Spec{"vibrato", "颤音", 0, 200, 0, 0, "%"},
    Spec{"transpose", "移调", -24, 24, 0, 0, "st"},
    Spec{"detune", "微调", -100, 100, 0, 0, "cent"},
    Spec{"a4", "A4", 415, 466, 440, 0, "Hz"},
    Spec{"formant", "共振峰保持", 0, 1, 1, 1, "", "off|on"},
    Spec{"formantShift", "共振峰移调", -12, 12, 0, 0, "st"},
    Spec{"range", "输入音域", 0, 5, 4, 1, "", "soprano|alto|tenor|bass|instrument|custom"},
    Spec{"rangeMinHz", "音域下限", 40, 1400, 65, 0, "Hz"},
    Spec{"rangeMaxHz", "音域上限", 45, 2000, 1100, 0, "Hz"},
    Spec{"latencyMode", "延迟模式", 0, 1, 0, 1, "", "low|quality"},
    Spec{"mix", "干湿比", 0, 100, 100, 0, "%"},
    Spec{"custom.0", notes[0], 0, 1, 1, 1}, Spec{"custom.1", notes[1], 0, 1, 1, 1},
    Spec{"custom.2", notes[2], 0, 1, 1, 1}, Spec{"custom.3", notes[3], 0, 1, 1, 1},
    Spec{"custom.4", notes[4], 0, 1, 1, 1}, Spec{"custom.5", notes[5], 0, 1, 1, 1},
    Spec{"custom.6", notes[6], 0, 1, 1, 1}, Spec{"custom.7", notes[7], 0, 1, 1, 1},
    Spec{"custom.8", notes[8], 0, 1, 1, 1}, Spec{"custom.9", notes[9], 0, 1, 1, 1},
    Spec{"custom.10", notes[10], 0, 1, 1, 1}, Spec{"custom.11", notes[11], 0, 1, 1, 1},
    Spec{"bypass.0", notes[0], 0, 1, 0, 1}, Spec{"bypass.1", notes[1], 0, 1, 0, 1},
    Spec{"bypass.2", notes[2], 0, 1, 0, 1}, Spec{"bypass.3", notes[3], 0, 1, 0, 1},
    Spec{"bypass.4", notes[4], 0, 1, 0, 1}, Spec{"bypass.5", notes[5], 0, 1, 0, 1},
    Spec{"bypass.6", notes[6], 0, 1, 0, 1}, Spec{"bypass.7", notes[7], 0, 1, 0, 1},
    Spec{"bypass.8", notes[8], 0, 1, 0, 1}, Spec{"bypass.9", notes[9], 0, 1, 0, 1},
    Spec{"bypass.10", notes[10], 0, 1, 0, 1}, Spec{"bypass.11", notes[11], 0, 1, 0, 1},
};
constexpr std::array<std::array<float, 2>, 5> ranges{{{135, 1150}, {110, 850}, {80, 650}, {55, 450}, {55, 1500}}};
int pitchClass(int pitch) noexcept { return (pitch % 12 + 12) % 12; }
float smooth(float x) noexcept { return x * x * (3 - 2 * x); }
int rounded(float x) noexcept { return int(std::round(x)); }
}

std::span<const Spec, parameterCount> specs() noexcept { return table; }

Values defaults() noexcept {
    Values result{};
    for (size_t i = 0; i < result.size(); ++i) result[i] = table[i].initial;
    return result;
}

int latencySamples(double rate, bool quality) noexcept { return std::max(1, int(rate * (quality ? .030 : .010))); }

int scaleIndex(const char* name) noexcept {
    for (int i = 0; i < std::size(scaleNames); ++i)
        if (std::strcmp(scaleNames[i], name) == 0) return i;
    return -1;
}

uint16_t scaleMask(int rootNote, int mode) noexcept {
    if (mode < 0 || mode >= std::size(scaleMasks)) return 0;
    const auto mask = scaleMasks[mode];
    const auto shift = pitchClass(rootNote);
    return uint16_t(((mask << shift) | (mask >> (12 - shift))) & 0xfff);
}

static_assert(std::atomic<uint64_t>::is_always_lock_free && std::atomic<double>::is_always_lock_free
              && std::atomic<float>::is_always_lock_free && std::atomic<uint16_t>::is_always_lock_free);

void History::publish(const Point& point) noexcept {
    const auto next = sequence.load(std::memory_order_relaxed) + 1;
    auto& slot = slots[(next - 1) % capacity];
    slot.tag.store(2 * next - 1);
    slot.seconds.store(point.seconds);
    slot.input.store(point.inputMidi);
    slot.confidence.store(point.confidence);
    slot.target.store(point.targetMidi);
    slot.correction.store(point.correctionCents);
    slot.notes.store(point.notes);
    slot.tag.store(2 * next);
    sequence.store(next);
}

bool History::read(uint64_t at, Point& result) const noexcept {
    if (at == 0) return false;
    const auto& slot = slots[(at - 1) % capacity];
    const auto tag = 2 * at;
    if (slot.tag.load() != tag) return false;
    result = {at, slot.seconds.load(), slot.input.load(), slot.confidence.load(),
        slot.target.load(), slot.correction.load(), slot.notes.load()};
    return slot.tag.load() == tag;
}

void DSP::SlopeGuard::reset() noexcept {
    first = end = 0;
    previousDry = previousOutput = 0;
}

float DSP::SlopeGuard::process(float dry, float proposed, int64_t sample, int window) noexcept {
    const auto delta = std::abs(dry - previousDry);
    const bool dryThrough = dry == proposed && previousDry == previousOutput;
    previousDry = dry;
    while (first != end && peaks[size_t(first)].sample <= sample - window) first = (first + 1) & (slots - 1);
    while (first != end) {
        const auto last = (end - 1) & (slots - 1);
        if (peaks[size_t(last)].delta > delta) break;
        end = last;
    }
    peaks[size_t(end)] = {sample, delta};
    end = (end + 1) & (slots - 1);
    if (dryThrough) return previousOutput = dry;
    // Limit isolated splice edges to the recent slew rate of the aligned dry
    // signal. The exact dry path stays transparent, including on impulses.
    const auto maximum = std::max(peaks[size_t(first)].delta * .98f, std::abs(previousOutput - dry) * .004f);
    previousOutput += std::clamp(proposed - previousOutput, -maximum, maximum);
    return previousOutput;
}

float DSP::LevelFollower::match(float dry, float wet, float step) noexcept {
    dryPower += step * (dry * dry - dryPower);
    wetPower += step * (wet * wet - wetPower);
    // A rapidly changing LPC model can amplify a few periods. Follow the
    // aligned source level so those transients cannot mask quiet voiced tails.
    const float ceiling = 1.08f * dryPower + 1.e-9f;
    return wetPower > ceiling ? wet * std::sqrt(ceiling / wetPower) : wet;
}

void DSP::prepare(double sampleRate) noexcept {
    rate = sampleRate;
    decimation = std::max(1, rounded(float(rate / 12000)));
    analysisRate = rate / decimation;
    lowpassStep = float(1 - std::exp(-2 * std::numbers::pi * 2100 / rate));
    detectionHop = std::max(1, rounded(float(rate * .005)));
    telemetryHop = std::max(1, rounded(float(rate * .010)));
    slopeWindow = std::clamp(rounded(float(rate * .0015)), 2, SlopeGuard::slots - 1);
    reset();
}

void DSP::reset(int64_t timelineSample) noexcept {
    cursor = 0;
    const auto gridPhase = [timelineSample](int hop) { return int((timelineSample % hop + hop) % hop); };
    analysisAt = analysisCount = held = voicedFrames = missedFrames = 0;
    decimationCount = gridPhase(decimation);
    detectIn = (detectionHop - gridPhase(detectionHop)) % detectionHop + 1;
    publishIn = telemetryHop - gridPhase(telemetryHop);
    note = pendingNote = -1;
    pendingFrames = harmonicHold = 0;
    inputMidi = centre = targetMidi = -1;
    previousInput = lowpass = lowpass2 = filtered = hz = certainty = correction = phase = 0;
    hzForShift = deltaHz = deltaTarget = wetGain = sourcePhase = grainMix = 0;
    activeNotes = 0;
    inverse.fill(0);
    envelope.fill(0);
    synthesis = {};
    levels = {};
    for (auto& slope : slopes) slope.reset();
    envelopeGain = 1;
}

float DSP::sample(const Ring& ring, int64_t at) const noexcept {
    return at >= 0 && cursor - at < ringSize ? ring[size_t(at) & (ringSize - 1)] : 0;
}

float DSP::interpolate(const Ring& ring, int delay, float offset) const noexcept {
    const int whole = int(std::floor(offset));
    const auto position = cursor - delay + whole;
    const float fraction = offset - float(whole);
    const float a = sample(ring, position);
    return a + fraction * (sample(ring, position + 1) - a);
}

void DSP::pushAnalysis(float mono) noexcept {
    // Low-pass before decimation and remove slowly varying input offsets.
    const float dc = mono - previousInput + .997f * filtered;
    previousInput = mono;
    filtered = dc;
    lowpass += lowpassStep * (dc - lowpass);
    lowpass2 += lowpassStep * (lowpass - lowpass2);
    if (++decimationCount < decimation) return;
    decimationCount = 0;
    analysis[size_t(analysisAt)] = analysis[size_t(analysisAt + analysisSize)] = lowpass2;
    analysisAt = (analysisAt + 1) & (analysisSize - 1);
    analysisCount = std::min(analysisSize, analysisCount + 1);
}

void DSP::detect(const Values& v) noexcept {
    const auto preset = rounded(v[range]);
    const float low = preset == 5 ? std::min(v[rangeMinHz], v[rangeMaxHz]) : ranges[size_t(preset)][0];
    const float high = preset == 5 ? std::max(v[rangeMinHz], v[rangeMaxHz]) : ranges[size_t(preset)][1];
    const int first = std::max(2, int(analysisRate / high));
    const int last = std::min(int(difference.size()) - 2, int(std::ceil(analysisRate / low)));
    const bool quality = v[latencyMode] >= .5f;
    // Place the long analysis window around the delayed dry signal. The short
    // window is already centered near the low-latency read position.
    const int lookback = quality ? int(analysisRate * .014) : 0;
    const int window = std::clamp(analysisCount - last - lookback - 1, 0,
        int(analysisRate * (quality ? .023 : .013)));
    certainty = 0;
    const auto* x = analysis.data() + analysisAt + analysisSize - lookback - window;
    float energy = 0;
    for (int j = 0; j < window; ++j) energy += x[j] * x[j];
    if (window >= int(analysisRate * .005) && first <= last && energy > window * 1.e-8f) {
        float accumulated = 0;
        int chosen = 0, best = 0, nearPrevious = 0;
        float chosenScore = 1, previousScore = 1;
        const int prior = hz > 0 && voicedFrames >= 2 ? rounded(float(analysisRate) / hz) : 0;
        const int priorRadius = std::max(2, prior / 12);
        const int priorEnd = std::min(last, prior + priorRadius);
        const auto troughScore = [&](int lag) {
            const float a = difference[size_t(lag-1)], b = difference[size_t(lag)], c = difference[size_t(lag+1)];
            const float curvature = a - 2*b + c;
            return curvature > 1.e-8f ? std::max(0.0f, b - .125f * (a-c) * (a-c) / curvature) : b;
        };
        difference[0] = 1;
        for (int lag = 1; lag <= last + 1; ++lag) {
            float error0 = 0, error1 = 0, error2 = 0, error3 = 0;
            const auto* y = x - lag;
            int j = 0;
            for (; j + 3 < window; j += 4) {
                const float d0 = x[j] - y[j], d1 = x[j+1] - y[j+1];
                const float d2 = x[j+2] - y[j+2], d3 = x[j+3] - y[j+3];
                error0 += d0*d0; error1 += d1*d1; error2 += d2*d2; error3 += d3*d3;
            }
            for (; j < window; ++j) { const float d = x[j] - y[j]; error0 += d*d; }
            const float error = (error0 + error1) + (error2 + error3);
            accumulated += error;
            difference[size_t(lag)] = accumulated > 1.e-12f ? error * float(lag) / accumulated : 1;
            const int trough = lag - 1;
            if (chosen && (trough > std::max(chosen * 4 + 3, priorEnd)
                || (chosenScore < .022f && trough > priorEnd))) break;
            if (trough < first || difference[size_t(trough)] >= difference[size_t(trough-1)]
                || difference[size_t(trough)] > difference[size_t(lag)]) continue;
            if (best == 0 || difference[size_t(trough)] < difference[size_t(best)]) best = trough;
            const auto score = troughScore(trough);
            if (prior && std::abs(trough - prior) <= priorRadius && score < previousScore) {
                previousScore = score;
                nearPrevious = trough;
            }
            if (!chosen && score < .18f) {
                chosen = trough;
                chosenScore = score;
                if (score < .022f && trough >= priorEnd) break;
            } else if (chosen && chosenScore >= .022f && trough > chosen) {
                // Strong overtones can create an early trough at half or a
                // third of the period. Require a substantial improvement at
                // the first integer multiple before preferring the longer lag.
                const auto harmonic = rounded(float(trough) / float(chosen));
                if (harmonic >= 2 && harmonic <= 4 && std::abs(trough - harmonic * chosen) <= std::max(2, chosen / 8)
                    && score < chosenScore * .58f && chosenScore - score > .019f) {
                    chosen = trough;
                    chosenScore = score;
                    if (trough >= priorEnd) break;
                }
            }
            if (chosen && chosenScore < .022f && trough >= priorEnd) break;
        }
        if (!chosen && best && difference[size_t(best)] < (voicedFrames ? .38f : .30f)) {
            chosen = best;
            chosenScore = troughScore(best);
        }
        if (chosen && nearPrevious && nearPrevious != chosen) {
            const float ratio = float(std::max(chosen, nearPrevious)) / float(std::min(chosen, nearPrevious));
            const auto relation = rounded(ratio);
            if (relation >= 2 && relation <= 4 && std::abs(ratio - relation) < .16f
                && previousScore < .28f && previousScore < chosenScore + .12f) {
                // A brief harmonic flip should not restart a mostly steady
                // vowel. Accept a sustained change after two detection hops.
                if (harmonicHold++ < 2) chosen = nearPrevious;
                else harmonicHold = 0;
            } else harmonicHold = 0;
        } else harmonicHold = 0;
        if (chosen) {
            const float a = difference[size_t(chosen-1)], b = difference[size_t(chosen)], c = difference[size_t(chosen+1)];
            const float bend = a - 2*b + c;
            const float offset = bend > 1.e-8f ? std::clamp(.5f * (a-c) / bend, -.5f, .5f) : 0;
            hz = float(analysisRate) / (float(chosen) + offset);
            inputMidi = float(69 + 12 * std::log2(hz / v[a4]));
            certainty = std::clamp(1 - b, 0.0f, 1.0f);
            missedFrames = 0;
            voicedFrames = std::min(voicedFrames + 1, 2);
            return;
        }
    }
    if (++missedFrames >= 2 || (window > 0 && energy < window * 1.e-8f)) {
        hz = 0;
        inputMidi = centre = -1;
        voicedFrames = held = 0;
        harmonicHold = 0;
        note = -1;
    }
}

void DSP::fitEnvelope(float formantSemitones, int delay) noexcept {
    const auto fit = [&](float stride) {
        Coefficients coefficients{};
        std::array<double, lpcOrder + 1> autocorrelation{};
        std::array<float, 1024> window{};
        const int size = std::clamp(int(rate * .016 / stride), 80, int(window.size()));
        const int start = std::max(2, delay - rounded(float(size) * stride * .5f));
        for (int j = 0; j < size; ++j) {
            const float offset = -float(j) * stride;
            const float progress = float(j) / float(size - 1);
            const float weight = .08f + 3.68f * progress * (1 - progress);
            window[size_t(j)] = (interpolate(input[0], start, offset) + interpolate(input[1], start, offset)) * (.5f * weight);
            autocorrelation[0] += double(window[size_t(j)]) * window[size_t(j)];
        }
        if (autocorrelation[0] < 1.e-7) return std::pair{coefficients, 1.0f};
        for (int lag = 1; lag <= lpcOrder; ++lag) {
            double sum = 0;
            for (int j = lag; j < size; ++j) sum += double(window[size_t(j)]) * window[size_t(j-lag)];
            autocorrelation[size_t(lag)] = sum;
        }
        double error = autocorrelation[0] * 1.0015;
        std::array<double, lpcOrder> a{};
        for (int order = 0; order < lpcOrder; ++order) {
            double cross = autocorrelation[size_t(order + 1)];
            for (int k = 0; k < order; ++k) cross += a[size_t(k)] * autocorrelation[size_t(order - k)];
            const double reflection = std::clamp(-cross / error, -.98, .98);
            auto next = a;
            for (int k = 0; k < order; ++k) next[size_t(k)] += reflection * a[size_t(order - 1 - k)];
            next[size_t(order)] = reflection;
            a = next;
            error *= 1 - reflection * reflection;
        }
        float damping = .993f;
        for (int k = 0; k < lpcOrder; ++k) { coefficients[size_t(k)] = float(a[size_t(k)]) * damping; damping *= .993f; }
        return std::pair{coefficients, float(std::sqrt(error / autocorrelation[0]))};
    };
    auto [source, sourceGain] = fit(1);
    inverse = source;
    if (std::abs(formantSemitones) < .01f) { envelope = source; envelopeGain = 1; return; }
    auto [desired, desiredGain] = fit(std::exp2(formantSemitones / 12));
    envelope = desired;
    envelopeGain = std::clamp(desiredGain / sourceGain, .25f, 4.0f);
}

void DSP::selectTarget(const Values& v, const Targets& targets) noexcept {
    uint16_t fixed = scaleMask(rounded(v[root]), rounded(v[scale]));
    uint16_t bypass = 0;
    for (int i = 0; i < 12; ++i) {
        if (rounded(v[scale]) == 12 && v[size_t(customFirst+i)] >= .5f) fixed |= uint16_t(1 << i);
        if (v[size_t(bypassFirst+i)] >= .5f) bypass |= uint16_t(1 << i);
    }
    const auto source = rounded(v[scaleSource]);
    uint16_t mask = fixed;
    if (source == 1 && targets.key) mask = targets.key;
    if (source == 2 && targets.chord) mask = targets.chord | (v[chordScale] >= .5f ? (targets.key ? targets.key : fixed) : 0);
    else if (source == 2 && targets.key) mask = targets.key;
    if (source == 3) {
        mask = 0;
        for (int pitch = 0; pitch < 128; ++pitch)
            if (targets.midi[size_t(pitch)]) mask |= uint16_t(1 << pitchClass(pitch));
    }
    activeNotes = mask & ~bypass;
    int best = -1;
    const auto allowed = [&](int pitch) {
        return pitch >= 0 && pitch <= 127 && (activeNotes & (1 << pitchClass(pitch)))
            && (source != 3 || targets.midi[size_t(pitch)]);
    };
    if (hz > 0 && activeNotes && !(bypass & (1 << pitchClass(rounded(inputMidi))))) {
        const int near = rounded(inputMidi);
        for (int distance = 0; distance <= (source == 3 ? 127 : 12); ++distance) {
            const int direction = (float(near) > inputMidi ? -1 : 1);
            const int a = near + distance * direction, b = near - distance * direction;
            if (allowed(a)) { best = a; break; }
            if (allowed(b)) { best = b; break; }
        }
        const float hysteresis = .015f + .155f * std::min(1.0f, v[retuneMs] / 25);
        if (allowed(note) && best >= 0 && std::abs(float(note) - inputMidi) <= std::abs(float(best) - inputMidi) + hysteresis)
            best = note;
        // Confirm a neighboring note near a boundary. A new harmony or MIDI
        // restriction can invalidate the old target immediately.
        if (held >= 3 && allowed(note) && best >= 0 && std::abs(best - note) == 1
            && std::abs(inputMidi - .5f * float(best + note)) < .24f) {
            if (pendingNote == best) ++pendingFrames;
            else { pendingNote = best; pendingFrames = 1; }
            if (pendingFrames < 3) best = note;
        } else {
            pendingNote = -1;
            pendingFrames = 0;
        }
    }
    if (best < 0) {
        targetMidi = -1;
        note = -1;
        pendingNote = -1;
        pendingFrames = 0;
        correction = deltaTarget = 0;
        held = 0;
        return;
    }
    if (best != note || centre < 0) { held = 0; centre = inputMidi; note = best; }
    held = std::min(held + 1, 80);
    centre += .045f * (inputMidi - centre);
    targetMidi = float(best) + v[detune] * .01f + v[transpose];
    const float deviation = float(best) + v[detune] * .01f - inputMidi;
    const float modulation = (inputMidi - centre) * v[vibrato] * .01f;
    const float desired = std::abs(deviation) * 100 < v[flexCents] ? 0 : deviation + modulation;
    const float humanizeMs = v[humanize] * 2 * smooth(std::min(1.0f, float(held) / 80));
    const float milliseconds = v[retuneMs] + humanizeMs;
    correction += (milliseconds > 0 ? 1 - std::exp(-5 / milliseconds) : 1) * (desired - correction);
    deltaTarget = hz * (std::exp2((correction + v[transpose]) / 12) - 1);
}

void DSP::process(float* left, float* right, int count, const Values& v, const Targets& targets,
                  double editSeconds, bool processWet) noexcept {
    const int delay = latencySamples(rate, v[latencyMode] >= .5f);
    const float inverseRate = float(1 / rate);
    const float wetStep = std::min(1.0f, 250 * inverseRate);
    const float levelStep = std::min(1.0f, 125 * inverseRate);
    const float fullMix = v[mix] * .01f;
    const bool keepFormants = v[formant] >= .5f;
    const float formantSemitones = keepFormants ? v[formantShift] : 0;
    // A transposed waveform can bring a steep portion of the cycle forward.
    // Keep more of the aligned dry cycle in the slew reference for big shifts.
    const int slewWindow = std::abs(v[transpose]) >= 3 ? std::min(slopeWindow * 4, SlopeGuard::slots - 1) : slopeWindow;
    for (int i = 0; i < count; ++i, ++cursor) {
        const auto write = size_t(cursor) & (ringSize - 1);
        input[0][write] = left[i];
        input[1][write] = right ? right[i] : left[i];
        pushAnalysis((input[0][write] + input[1][write]) * .5f);
        if (--detectIn <= 0) {
            detectIn = detectionHop;
            detect(v);
            selectTarget(v, targets);
            if (hz > 0 && hzForShift == 0) hzForShift = hz;
            if (keepFormants && processWet && fullMix > 0 && targetMidi >= 0
                && (std::abs(deltaTarget) > .25f || std::abs(formantSemitones) > .01f))
                fitEnvelope(formantSemitones, delay);
        }
        const bool active = processWet && targetMidi >= 0 && voicedFrames >= 2
            && (std::abs(deltaTarget) > .05f || std::abs(formantSemitones) > .01f || (wetGain > .01f && std::abs(phase) > .001f));
        wetGain += wetStep * ((active ? fullMix : 0) - wetGain);
        const bool shifted = wetGain > 1.e-4f && hzForShift > 0;
        if (shifted && hz > 0) hzForShift += .015f * (hz - hzForShift);
        deltaHz += .04f * (deltaTarget - deltaHz);
        float a = 0, b = 0, blend = 1;
        float grainA = 0, grainB = 0, grainBlend = 0;
        float pitchGain = 1;
        if (shifted) {
            const float period = float(rate) / hzForShift;
            phase += deltaHz * inverseRate;
            phase -= std::floor(phase);
            sourcePhase += hzForShift * inverseRate;
            sourcePhase -= std::floor(sourcePhase);
            const float ceiling = std::min(period, float(delay - 2));
            a = (phase - std::ceil(phase - ceiling / period)) * period;
            b = a - period;
            blend = smooth(std::clamp((ceiling - a) / period, 0.0f, 1.0f));
            // Resampling up makes waveform slopes steeper. Apply proportional
            // headroom before the slew guard so harmonic peaks keep their shape.
            if (deltaHz > 0) pitchGain = hzForShift / (hzForShift + deltaHz);
            const float ratio = (hzForShift + deltaHz) / hzForShift;
            // For ordinary correction, keep the wave inside each grain at
            // its original speed and place grain centres on the output period.
            // Extreme shifts still use the LPC synthesis path.
            const float wanted = keepFormants && std::abs(formantSemitones) < .01f
                ? 1 - smooth(std::clamp((std::abs(ratio - 1) - .065f) * 15, 0.0f, 1.0f)) : 0;
            grainMix += wetStep * (wanted - grainMix);
            if (grainMix > 1.e-4f) {
                const float combined = sourcePhase + phase;
                const float outputPhase = combined - std::floor(combined);
                const auto readAt = [&](float relativeCycle) {
                    const float position = sourcePhase + relativeCycle / std::max(.1f, ratio);
                    const float offset = (std::round(position) - position) * period;
                    return offset <= ceiling ? offset : offset - period;
                };
                grainA = readAt(-outputPhase);
                grainB = readAt(1 - outputPhase);
                grainBlend = smooth(outputPhase);
            }
        } else if (!active) {
            phase = sourcePhase = grainMix = 0;
            hzForShift = hz;
        }
        for (int channel = 0; channel < 2; ++channel) {
            const auto c = size_t(channel);
            const float dry = sample(input[c], cursor - delay);
            float wet = dry;
            if (keepFormants) {
                float excitation = input[c][write];
                for (int tap = 0; tap < lpcOrder; ++tap)
                    excitation += inverse[size_t(tap)] * sample(input[c], cursor - tap - 1);
                residual[c][write] = excitation;
            }
            if (shifted) {
                const auto& source = keepFormants ? residual[c] : input[c];
                const float first = interpolate(source, delay, a), second = interpolate(source, delay, b);
                wet = second + blend * (first - second);
                if (keepFormants) {
                    wet *= envelopeGain;
                    for (int tap = 0; tap < lpcOrder; ++tap)
                        wet -= envelope[size_t(tap)] * synthesis[c][size_t(cursor-tap-1) & (lpcOrder-1)];
                    wet = std::clamp(wet, -4.0f, 4.0f);
                }
            }
            synthesis[c][size_t(cursor) & (lpcOrder-1)] = wet;
            if (shifted && grainMix > 1.e-4f) {
                const float first = interpolate(input[c], delay, grainA), second = interpolate(input[c], delay, grainB);
                const float grains = first + grainBlend * (second - first);
                wet += grainMix * (grains - wet);
            }
            const float matched = levels[c].match(dry, pitchGain * wet, levelStep);
            const float output = slopes[c].process(dry, dry + wetGain * (matched - dry), cursor, slewWindow);
            if (channel == 0) left[i] = output;
            else if (right) right[i] = output;
        }
        if (--publishIn <= 0) {
            publishIn = telemetryHop;
            telemetry.publish({0, editSeconds + double(i) / rate, inputMidi, certainty, targetMidi,
                               hz > 0 ? (correction + (targetMidi >= 0 ? v[transpose] : 0)) * 100 : 0, activeNotes});
        }
    }
}
} // namespace afm::pitchTune
