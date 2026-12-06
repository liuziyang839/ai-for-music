// Physical-model engine for afm_physmod (see PhysModDSP.h for the models and laws).
#include "PhysModDSP.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <map>

namespace afm::physmod {
namespace {
constexpr double pi = 3.141592653589793;
constexpr double silence = 1.0e-5;          // -100 dB: a note ends below this
constexpr double fadeSeconds = .003;
constexpr double maxLoopGain = .99999;
constexpr int voiceSlots = polyphony + 16;  // room for strikes that are fading out

constexpr std::array<ParameterSpec, parameterCount> specs{{
    {"model", "模型", 0, 1, 0, 1, "", "拨弦|敲击"},
    {"material", "材质", 0, 3, 0, 1, "", "木琴|金属条|钟|鼓膜"},
    {"decay", "延音", .1f, 30, 4, 0, "s"},
    {"damping", "高频阻尼", 0, 100, 40, 0, "%"},
    {"hardness", "硬度", 0, 100, 50, 0, "%"},
    {"position", "激励位置", 2, 50, 18, 0, "%"},
    {"body", "共鸣体", 0, 100, 30, 0, "%"},
    {"release", "制音", 10, 3000, 250, 0, "ms"},
    {"velocity", "力度灵敏度", 0, 3, 1, 0, "×"},
    {"tone", "音色", -12, 12, 0, 0, "dB"},
    {"spread", "声像展开", 0, 100, 30, 0, "%"},
    {"gain", "总音量", -48, 12, -18, 0, "dB"},
    {"tune", "微调", -100, 100, 0, 0, "cent"},
}};

constexpr std::array<Mode, 3> tunedBarModes{{{1, 1}, {4, .45}, {10, .2}}};
constexpr std::array<Mode, 5> freeBarModes{{{1, 1}, {2.756, .7}, {5.404, .5}, {8.933, .35}, {13.344, .25}}};
constexpr std::array<Mode, 7> bellModes{{{.5, .45}, {1, 1}, {1.2, .7}, {1.5, .5}, {2, .8}, {2.5, .35}, {3, .25}}};
constexpr std::array<Mode, 7> membraneModes{{{1, 1}, {1.594, .8}, {2.136, .65}, {2.296, .55}, {2.653, .45}, {2.918, .4}, {3.156, .35}}};

const std::map<std::string, int, std::less<>>& ids() {
    static const auto map = [] {
        std::map<std::string, int, std::less<>> result;
        for (int i = 0; i < parameterCount; ++i) result[specs[(size_t)i].id] = i;
        return result;
    }();
    return map;
}
inline double pitchScale(int note) { return std::exp2(-(note - 60) / 24.0); }
inline double perSample(double seconds, double rate) { return std::pow(10.0, -3.0 / std::max(1.0, seconds * rate)); }
inline double dbToGain(double db) { return std::pow(10.0, db / 20.0); }
/** |H(w)| and phase delay (samples) of the loss filter H(z) = (1 - S) + S z^-1. */
double lossMagnitude(double S, double w) { return std::sqrt((1 - S) * (1 - S) + S * S + 2 * S * (1 - S) * std::cos(w)); }
double lossDelay(double S, double w) { return w <= 0 ? S : std::atan2(S * std::sin(w), (1 - S) + S * std::cos(w)) / w; }
}

std::span<const ParameterSpec> parameterSpecs() { return specs; }
const Settings& defaultSettings() {
    static const Settings defaults = [] {
        Settings s{};
        for (int i = 0; i < parameterCount; ++i) s[(size_t)i] = specs[(size_t)i].initial;
        return s;
    }();
    return defaults;
}
int parameterIndex(std::string_view id) {
    const auto found = ids().find(id);
    return found == ids().end() ? -1 : found->second;
}
const char* materialName(int m) {
    switch (m) { case freeBar: return "金属条"; case bell: return "钟"; case membrane: return "鼓膜"; default: return "木琴"; }
}
std::span<const Mode> materialModes(int m) {
    switch (m) {
        case freeBar: return freeBarModes;
        case bell: return bellModes;
        case membrane: return membraneModes;
        default: return tunedBarModes;
    }
}

struct PhysModEngine::Voice {
    bool active = false, keyDown = false, sustained = false, fading = false, plucked = true;
    int note = 0;
    uint64_t order = 0;
    double hammer = 1, f0 = 261.6;
    // string loop
    std::vector<float> line, excite;
    int length = 1, at = 0, exciteAt = 0;
    double S = 0, eta = 0, lossAtF0 = 1, previous = 0, apIn = 0, apOut = 0, envelope = 1;
    // modes
    int modes = 0, pulse = 1, elapsed = 0;
    double ringPeak = 0;
    std::array<std::complex<double>, maxModes> z{}, rotation{};
    std::array<double, maxModes> drive{}, ratio{};
    double fade = 1, fadeStep = 0;
};

PhysModEngine::PhysModEngine() : voices(voiceSlots) {}
PhysModEngine::~PhysModEngine() = default;

void PhysModEngine::prepare(double sampleRate) {
    rate = sampleRate > 0 ? sampleRate : 48000;
    maxDelay = (int)std::ceil(rate / 15.0) + 4;   // down to 15 Hz
    for (auto& v : voices) { v.line.assign((size_t)maxDelay, 0.0f); v.excite.reserve((size_t)maxDelay + 2); }
    reset();
}
void PhysModEngine::reset() noexcept {
    for (auto& v : voices) {
        auto line = std::move(v.line);
        auto excite = std::move(v.excite);
        v = Voice{};
        v.line = std::move(line);
        v.excite = std::move(excite);
        std::fill(v.line.begin(), v.line.end(), 0.0f);
    }
    for (auto& r : bodyState) r.fill(0);
    toneState.fill(0);
    pedalDown = false;
    lastPeak = 0;
    age = 0;
}

void PhysModEngine::noteOn(int note, float velocity, const Settings& s) noexcept {
    if (note < 0 || note > 127) return;
    if (velocity <= 0) { noteOff(note); return; }
    if (voices.empty() || voices.front().line.empty()) prepare(rate);
    const auto startFade = [&](Voice& v) {
        if (!v.active || v.fading) return;
        v.fading = true;
        v.fadeStep = 1.0 / std::max(1.0, fadeSeconds * rate);
    };
    int sounding = 0;
    for (auto& v : voices) {
        if (v.active && !v.fading && v.note == note) startFade(v);   // re-struck: the old strike fades out over 3 ms
        if (v.active && !v.fading) ++sounding;
    }
    while (sounding >= polyphony) {   // keep 32 notes: fade the oldest (released ones first)
        Voice* oldest = nullptr;
        for (auto& v : voices)
            if (v.active && !v.fading) {
                const bool damped = !v.keyDown && !v.sustained, oldestDamped = oldest && !oldest->keyDown && !oldest->sustained;
                if (!oldest || (damped && !oldestDamped) || (damped == oldestDamped && v.order < oldest->order)) oldest = &v;
            }
        if (!oldest) break;
        startFade(*oldest);
        --sounding;
    }
    Voice* slot = nullptr;
    for (auto& v : voices) if (!v.active) { slot = &v; break; }
    if (!slot) for (auto& v : voices) if (!slot || v.fade * v.envelope * v.hammer < slot->fade * slot->envelope * slot->hammer) slot = &v;
    auto line = std::move(slot->line);
    auto excite = std::move(slot->excite);
    *slot = Voice{};
    slot->line = std::move(line);
    slot->excite = std::move(excite);
    auto& v = *slot;
    v.active = v.keyDown = true;
    v.note = note;
    v.order = ++age;
    const double vel = std::clamp((double)velocity, 0.0, 1.0), sensitivity = s[Parameter::velocity];
    v.hammer = sensitivity <= 0 ? 1.0 : std::pow(vel, sensitivity);
    v.f0 = std::max(rate / (maxDelay - 4), 440.0 * std::exp2((note - 69) / 12.0 + s[tune] / 1200.0));
    const double he = std::clamp((double)s[hardness], 0.0, 100.0) / 100 * (.6 + .4 * vel);
    const double where = std::clamp((double)s[position], 2.0, 50.0) / 100;
    v.plucked = s[model] < .5f;
    if (v.plucked) {
        const double w0 = 2 * pi * v.f0 / rate, P = rate / v.f0;
        v.S = std::clamp((double)s[damping], 0.0, 100.0) / 200;
        v.lossAtF0 = lossMagnitude(v.S, w0);
        const double remainder = P - lossDelay(v.S, w0);
        v.length = std::clamp((int)std::floor(remainder - .5), 1, (int)v.line.size());
        const double d = remainder - v.length;
        v.eta = std::sin(w0 * (1 - d) / 2) / std::sin(w0 * (1 + d) / 2);
        // The ideal pluck, injected into the empty loop over exactly one period (samples at u = n / P): a triangle with
        // its apex at the pluck position, mean removed, rounded by the pick. Injected over the true period P (not the
        // integer delay), the shape lines up with the loop's modes, so harmonic k starts at sin(k pi beta) / k^2.
        // One period of P samples: ceil(P) samples, the last one weighted by the fraction of a sample left (so the period
        // is exactly P long and the mean is removed over it); the period starts where the shape crosses its mean
        // (u = beta / 2), so the pluck sets out from zero instead of jumping (a circular shift: the spectrum is the same).
        const int n = std::clamp((int)std::ceil(P), 1, (int)v.line.size());
        std::vector<double> shape((size_t)n), weight((size_t)n, 1.0);
        weight[(size_t)n - 1] = std::clamp(P - (n - 1), 0.0, 1.0);
        double mean = 0;
        for (int i = 0; i < n; ++i) {
            const double u = std::fmod(where / 2 + i / P, 1.0);
            shape[(size_t)i] = u < where ? u / where : (1 - u) / (1 - where);
            mean += shape[(size_t)i] * weight[(size_t)i];
        }
        mean /= P;
        for (auto& x : shape) x -= mean;
        const double fc = std::min(.45 * rate, v.f0 * std::exp2(8 * he));
        if (fc < .449 * rate) {   // zero-phase one-pole low-pass, run around the period until it settles
            const double a = std::exp(-2 * pi * fc / rate);
            for (int direction = 0; direction < 2; ++direction) {
                double state = 0;
                for (int pass = 0; pass < 3; ++pass)
                    for (int k = 0; k < n; ++k) {
                        const int i = direction == 0 ? k : n - 1 - k;
                        state = (1 - a) * shape[(size_t)i] + a * state;
                        if (pass == 2) shape[(size_t)i] = state;
                    }
            }
        }
        double largest = 0;
        for (const auto x : shape) largest = std::max(largest, std::abs(x));
        v.excite.resize((size_t)n);
        for (int i = 0; i < n; ++i) v.excite[(size_t)i] = (float)(largest > 0 ? shape[(size_t)i] * weight[(size_t)i] / largest * v.hammer : 0.0);
        std::fill(v.line.begin(), v.line.begin() + v.length, 0.0f);
        v.at = v.exciteAt = 0;
        v.envelope = 1;
    } else {
        const auto table = materialModes((int)std::lround(s[material]));
        const double tau = (.5 + 7.5 * (1 - he)) * .001;
        v.pulse = std::max(1, (int)std::lround(tau * rate));
        double area = 0;
        for (int m = 0; m < v.pulse; ++m) area += std::sin(pi * (m + .5) / v.pulse);
        v.modes = 0;
        for (size_t k = 0; k < table.size() && v.modes < maxModes; ++k) {
            const double hz = table[k].ratio * v.f0;
            if (hz >= .45 * rate) continue;
            const double weight = std::abs(std::sin(pi * (double)(k + 1) * where));
            const int m = v.modes++;
            v.ratio[(size_t)m] = table[k].ratio;
            v.drive[(size_t)m] = table[k].level * weight * v.hammer / area;
            v.z[(size_t)m] = 0;
            const double w = 2 * pi * hz / rate;
            v.rotation[(size_t)m] = {std::cos(w), std::sin(w)};
        }
        v.elapsed = 0;
        v.envelope = 1;
    }
}

void PhysModEngine::noteOff(int note) noexcept {
    for (auto& v : voices)
        if (v.active && v.keyDown && v.note == note) {
            v.keyDown = false;
            v.sustained = pedalDown;
        }
}
void PhysModEngine::sustain(bool down) noexcept {
    pedalDown = down;
    if (!down) for (auto& v : voices) v.sustained = false;
}
void PhysModEngine::allNotesOff() noexcept {
    pedalDown = false;
    for (auto& v : voices) v.keyDown = v.sustained = false;
}
int PhysModEngine::activeVoices() const noexcept {
    return (int)std::count_if(voices.begin(), voices.end(), [](const Voice& v) { return v.active; });
}
std::vector<std::pair<int, float>> PhysModEngine::sounding() const {
    std::vector<std::pair<int, float>> result;
    for (const auto& v : voices) {
        if (!v.active || v.fading) continue;
        const auto level = (float)std::clamp(v.envelope * v.hammer, 0.0, 1.0);
        auto found = std::find_if(result.begin(), result.end(), [&](const auto& p) { return p.first == v.note; });
        if (found == result.end()) result.emplace_back(v.note, level);
        else found->second = std::max(found->second, level);
    }
    std::sort(result.begin(), result.end());
    return result;
}

void PhysModEngine::render(float* left, float* right, int frames, const Settings& s) noexcept {
    if (frames <= 0) return;
    std::fill(left, left + frames, 0.0f);
    std::fill(right, right + frames, 0.0f);
    const double spreadAmount = std::clamp((double)s[spread], 0.0, 100.0) / 100;
    const double alpha = 2 * std::clamp((double)s[damping], 0.0, 100.0) / 100;
    for (auto& v : voices) {
        if (!v.active) continue;
        const bool damped = !v.keyDown && !v.sustained;
        const double t60 = std::max(.01, (double)s[decay] * pitchScale(v.note)), released = std::max(.005, s[release] * .001);
        const double pan = spreadAmount * std::clamp((v.note - 60) / 36.0, -1.0, 1.0);
        const double angle = (pan + 1) * pi / 4, gl = std::cos(angle) * 1.4142135623730951, gr = std::sin(angle) * 1.4142135623730951;
        if (v.plucked) {
            double rho = std::pow(10.0, -3.0 / (t60 * v.f0));
            if (damped) rho = std::min(rho, std::pow(10.0, -3.0 / (released * v.f0)));
            const double g = std::min(maxLoopGain, rho / v.lossAtF0);
            const double envelopeStep = std::pow(g * v.lossAtF0, v.f0 / rate);   // the fundamental's fall per sample
            for (int i = 0; i < frames; ++i) {
                const double x = v.line[(size_t)v.at];
                const double lossy = (1 - v.S) * x + v.S * v.previous;
                v.previous = x;
                const double shifted = v.eta * lossy + v.apIn - v.eta * v.apOut;
                v.apIn = lossy; v.apOut = shifted;
                double out = g * shifted;   // the signal entering the delay: the pluck goes out at once
                if (v.exciteAt < (int)v.excite.size()) out += v.excite[(size_t)v.exciteAt++];
                v.line[(size_t)v.at] = (float)out;
                if (++v.at >= v.length) v.at = 0;
                if (v.fading) { out *= v.fade; v.fade -= v.fadeStep; }
                left[i] += (float)(out * gl);
                right[i] += (float)(out * gr);
                v.envelope *= envelopeStep;
                if (v.fading && v.fade <= 0) { v.active = false; break; }
            }
            if (v.active && v.exciteAt >= (int)v.excite.size() && v.envelope * v.hammer < silence) v.active = false;
        } else {
            std::array<std::complex<double>, maxModes> step{};
            const double releaseStep = perSample(released, rate);
            for (int m = 0; m < v.modes; ++m) {
                double r = perSample(t60 * std::pow(v.ratio[(size_t)m], -alpha), rate);
                if (damped) r = std::min(r, releaseStep);
                step[(size_t)m] = r * v.rotation[(size_t)m];
            }
            for (int i = 0; i < frames; ++i) {
                const double force = v.elapsed < v.pulse ? std::sin(pi * (v.elapsed + .5) / v.pulse) : 0.0;
                ++v.elapsed;
                double out = 0;
                for (int m = 0; m < v.modes; ++m) {
                    auto& z = v.z[(size_t)m];
                    z = z * step[(size_t)m] + v.drive[(size_t)m] * force;
                    out += z.imag();
                }
                if (v.fading) { out *= v.fade; v.fade -= v.fadeStep; }
                left[i] += (float)(out * gl);
                right[i] += (float)(out * gr);
                if (v.fading && v.fade <= 0) { v.active = false; break; }
            }
            double largest = 0;
            for (int m = 0; m < v.modes; ++m) largest = std::max(largest, std::abs(v.z[(size_t)m]));
            v.ringPeak = std::max(v.ringPeak, largest);
            v.envelope = v.ringPeak > 0 ? largest / v.ringPeak : 1.0;   // 1 at the strike's peak, falling with the ring
            if (v.active && v.elapsed > v.pulse && largest < silence) v.active = false;
        }
    }

    // body resonances, tone shelf and output gain, per channel
    const double bodyAmount = std::clamp((double)s[body], 0.0, 100.0) / 100;
    const double toneAmount = dbToGain(s[tone]) - 1, output = dbToGain(s[gain]);
    const double toneG = [&] { const auto t = std::tan(pi * std::min(toneCorner, .45 * rate) / rate); return t / (1 + t); }();
    std::array<double, 3> k{}, a1{}, a2{}, a3{};
    for (size_t r = 0; r < bodyModes.size(); ++r) {
        const double g = std::tan(pi * std::min(bodyModes[r].hz, .45 * rate) / rate);
        k[r] = 1 / bodyModes[r].q;
        a1[r] = 1 / (1 + g * (g + k[r])); a2[r] = g * a1[r]; a3[r] = g * a2[r];
    }
    float blockPeak = 0;
    for (int i = 0; i < frames; ++i) {
        for (int c = 0; c < 2; ++c) {
            float& sample = c == 0 ? left[i] : right[i];
            double x = sample, resonance = 0;
            for (size_t r = 0; r < bodyModes.size(); ++r) {
                auto& st = bodyState[r];
                double& ic1 = st[(size_t)c * 2];
                double& ic2 = st[(size_t)c * 2 + 1];
                const double v3 = x - ic2, v1 = a1[r] * ic1 + a2[r] * v3, v2 = ic2 + a2[r] * ic1 + a3[r] * v3;
                ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
                resonance += bodyModes[r].weight * k[r] * v1;   // k v1: unity gain at the centre
            }
            double y = x + bodyAmount * resonance;
            const double vv = (y - toneState[(size_t)c]) * toneG, low = vv + toneState[(size_t)c];
            toneState[(size_t)c] = low + vv;
            y += toneAmount * (y - low);
            sample = (float)(y * output);
            blockPeak = std::max(blockPeak, std::abs(sample));
        }
    }
    lastPeak = blockPeak;
}
}
