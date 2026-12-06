// Electric piano engine for afm_epiano (see EPianoDSP.h for the models and laws).
#include "EPianoDSP.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <map>

namespace afm::epiano {
namespace {
constexpr double pi = 3.141592653589793;
constexpr double silence = 1.0e-5;                 // -100 dB: a strike ends below this
constexpr double lorentzSlopeMax = 0.649519052838329;   // max |d/dy 1/(1+y^2)| = 3 sqrt(3) / 8 at y = 1/sqrt(3)
constexpr double fadeSeconds = .003;
constexpr int voiceSlots = polyphony + 16;         // room for strikes that are fading out
constexpr int firTaps = 95;                        // decimation low-pass: Kaiser (beta 8) windowed sinc, cutoff 0.22 fs2

constexpr std::array<ParameterSpec, parameterCount> specs{{
    {"model", "模型", 0, 1, 0, 1, "", "音叉|簧片"},
    {"voicing", "拾音偏移", 0, 100, 40, 0, "%"},
    {"bark", "拾音驱动", 0, 100, 30, 0, "%"},
    {"bell", "钟声泛音", -60, 0, -20, 0, "dB"},
    {"bellDecay", "钟声衰减", 20, 3000, 300, 0, "ms"},
    {"decay", "延音", .5f, 30, 9, 0, "s"},
    {"release", "制音", 10, 2000, 160, 0, "ms"},
    {"velocity", "力度灵敏度", 0, 3, 1.5f, 0, "×"},
    {"bass", "低音", -12, 12, 0, 0, "dB"},
    {"treble", "高音", -12, 12, 0, 0, "dB"},
    {"drive", "功放推动", 0, 24, 0, 0, "dB"},
    {"gain", "总音量", -48, 12, -15, 0, "dB"},
    {"tremRate", "颤音速度", .5f, 10, 4.5f, 0, "Hz"},
    {"tremDepth", "颤音深度", 0, 100, 0, 0, "%"},
    {"tremMode", "颤音方式", 0, 1, 0, 1, "", "声像|音量"},
    {"tune", "微调", -100, 100, 0, 0, "cent"},
}};

const std::map<std::string, int, std::less<>>& ids() {
    static const auto map = [] {
        std::map<std::string, int, std::less<>> result;
        for (int i = 0; i < parameterCount; ++i) result[specs[(size_t)i].id] = i;
        return result;
    }();
    return map;
}

inline double pitchScale(int note) { return std::exp2(-(note - 60) / 24.0); }   // T60 halves every two octaves up
inline double t60Step(double seconds, double rate) { return std::pow(10.0, -3.0 / std::max(1.0, seconds * rate)); }
inline double dbToGain(double db) { return std::pow(10.0, db / 20.0); }

double besselI0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 50; ++k) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}
std::vector<double> designDecimator() {
    constexpr double cutoff = .22, beta = 8;
    std::vector<double> taps(firTaps);
    const double middle = (firTaps - 1) / 2.0;
    double sum = 0;
    for (int n = 0; n < firTaps; ++n) {
        const double t = n - middle, r = t / middle;
        const double sinc = t == 0 ? 2 * cutoff : std::sin(2 * pi * cutoff * t) / (pi * t);
        taps[(size_t)n] = sinc * besselI0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / besselI0(beta);
        sum += taps[(size_t)n];
    }
    for (auto& tap : taps) tap /= sum;
    return taps;
}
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
std::pair<int, int> keyRange(int m) { return m == reed ? std::pair{33, 96} : std::pair{28, 100}; }
const char* modelName(int m) { return m == reed ? "簧片" : "音叉"; }

struct EPianoEngine::Voice {
    bool active = false, keyDown = false, sustained = false, fading = false;
    int note = 0;
    uint64_t order = 0;
    double hammer = 1, velocity = 1;                   // h = v^sensitivity, and v
    std::complex<double> z1{1, 0}, z2{1, 0};           // mode oscillators: (cos, sin) of each mode's phase
    double e1 = 1, e2 = 1;                             // mode envelopes
    double elapsed = 0, contact = 1;                   // oversampled samples since the strike, hammer contact length
    double fade = 1, fadeStep = 0;
};

EPianoEngine::EPianoEngine() : voices(voiceSlots), fir(designDecimator()), history(2 * firTaps, 0.0) {}
EPianoEngine::~EPianoEngine() = default;

void EPianoEngine::prepare(double sampleRate) {
    rate = sampleRate > 0 ? sampleRate : 48000;
    reset();
}
void EPianoEngine::reset() noexcept {
    for (auto& v : voices) v = Voice{};
    std::fill(history.begin(), history.end(), 0.0);
    historyAt = 0;
    lfoPhase = bassState = trebleState = 0;
    pedalDown = false;
    lastPeak = 0;
}
int EPianoEngine::latencySamples() const noexcept { return (firTaps - 1) / 4; }   // 47 oversampled samples, about 23.5 at the output rate

void EPianoEngine::noteOn(int note, float velocity, const Settings& s) noexcept {
    if (note < 0 || note > 127) return;
    if (velocity <= 0) { noteOff(note); return; }
    const double rate2 = rate * 2;
    const auto startFade = [&](Voice& v) {
        if (!v.active || v.fading) return;
        v.fading = true;
        v.fadeStep = 1.0 / std::max(1.0, fadeSeconds * rate2);
    };
    int sounding = 0;
    for (auto& v : voices) {
        if (v.active && !v.fading && v.note == note) startFade(v);   // re-strike: the old strike fades out over 3 ms
        if (v.active && !v.fading) ++sounding;
    }
    while (sounding >= polyphony) {   // keep 32 keys: fade the oldest (released keys first)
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
    if (!slot)   // every slot is still fading out: reuse the quietest
        for (auto& v : voices) if (!slot || v.fade * v.e1 * v.hammer < slot->fade * slot->e1 * slot->hammer) slot = &v;
    const double v = std::clamp((double)velocity, 0.0, 1.0);
    const double sensitivity = s[Parameter::velocity];
    *slot = Voice{};
    slot->active = slot->keyDown = true;
    slot->note = note;
    slot->order = ++age;
    slot->velocity = v;
    slot->hammer = sensitivity <= 0 ? 1.0 : std::pow(v, sensitivity);
    slot->contact = std::max(1.0, (3.0 - 2.0 * v) * .001 * rate2);
}

void EPianoEngine::noteOff(int note) noexcept {
    for (auto& v : voices)
        if (v.active && v.keyDown && v.note == note) {
            v.keyDown = false;
            v.sustained = pedalDown;
        }
}
void EPianoEngine::sustain(bool down) noexcept {
    pedalDown = down;
    if (!down) for (auto& v : voices) v.sustained = false;
}
void EPianoEngine::allNotesOff() noexcept {
    pedalDown = false;
    for (auto& v : voices) v.keyDown = v.sustained = false;
}
int EPianoEngine::activeVoices() const noexcept {
    return (int)std::count_if(voices.begin(), voices.end(), [](const Voice& v) { return v.active; });
}
std::vector<std::pair<int, float>> EPianoEngine::sounding() const {
    std::vector<std::pair<int, float>> result;
    for (const auto& v : voices) {
        if (!v.active || v.fading) continue;
        const auto level = (float)std::clamp(v.e1 * v.hammer, 0.0, 1.0);
        auto found = std::find_if(result.begin(), result.end(), [&](const auto& p) { return p.first == v.note; });
        if (found == result.end()) result.emplace_back(v.note, level);
        else found->second = std::max(found->second, level);
    }
    std::sort(result.begin(), result.end());
    return result;
}

void EPianoEngine::render(float* left, float* right, int frames, const Settings& s) noexcept {
    if (frames <= 0) return;
    const double rate2 = rate * 2;
    const bool reedModel = s[model] >= .5f;
    const double voicingAmount = std::clamp((double)s[voicing], 0.0, 100.0) / 100, barkAmount = std::clamp((double)s[bark], 0.0, 100.0) / 100;
    const double rest = reedModel ? .4 * voicingAmount : 1.2 * voicingAmount;
    const double swingMax = reedModel ? .02 + .78 * barkAmount : .02 + 1.48 * barkAmount;
    const double normal = (reedModel ? (1 - rest) * (1 - rest) : 1 / lorentzSlopeMax) / swingMax;
    const double bellLevel = dbToGain(s[bell]);
    const double releaseStep = t60Step(s[release] * .001, rate2);
    const double tuneRatio = std::exp2(s[tune] / 1200.0);

    mono.assign((size_t)frames * 2, 0.0f);
    for (auto& v : voices) {
        if (!v.active) continue;
        const double f0 = 440.0 * std::exp2((v.note - 69) / 12.0) * tuneRatio;
        const double w = 2 * pi * f0 / rate2;
        const bool hasBell = bellRatio * f0 < .45 * rate;    // drop the bell above the output's band
        const std::complex<double> r1{std::cos(w), std::sin(w)}, r2{std::cos(w * bellRatio), std::sin(w * bellRatio)};
        const bool damped = !v.keyDown && !v.sustained;
        double step1 = t60Step(s[decay] * pitchScale(v.note), rate2), step2 = t60Step(s[bellDecay] * .001 * pitchScale(v.note), rate2);
        if (damped) { step1 = std::min(step1, releaseStep); step2 = std::min(step2, releaseStep); }
        const double swing = swingMax * v.hammer;
        const double bellVelocity = hasBell ? bellLevel * v.hammer : 0.0;   // bell term of dx/dt / w
        const double bellDisplacement = bellVelocity / bellRatio;
        for (int i = 0; i < frames * 2; ++i) {
            double attack = 1;
            if (v.elapsed < v.contact) attack = .5 - .5 * std::cos(pi * v.elapsed / v.contact);
            v.elapsed += 1;
            const double x = attack * (v.e1 * v.z1.imag() + bellDisplacement * v.e2 * v.z2.imag());
            const double xd = attack * (v.e1 * v.z1.real() + bellVelocity * v.e2 * v.z2.real());
            const double y = rest + swing * x;
            double out;
            if (reedModel) {
                double limited = y, slope = 1;
                if (y > .8) { const double t = std::tanh((y - .8) / .15); limited = .8 + .15 * t; slope = 1 - t * t; }
                const double gap = 1 - limited;
                out = slope / (gap * gap) * swing * xd * normal;
            } else {
                const double q = 1 + y * y;
                out = 2 * y / (q * q) * swing * xd * normal;
            }
            if (v.fading) {
                out *= v.fade;
                v.fade -= v.fadeStep;
            }
            mono[(size_t)i] += (float)out;
            v.z1 *= r1; v.z2 *= r2;
            v.e1 *= step1; v.e2 *= step2;
            if (v.fading && v.fade <= 0) { v.active = false; break; }
        }
        v.z1 /= std::abs(v.z1); v.z2 /= std::abs(v.z2);
        if (v.active && v.elapsed >= v.contact && std::max(v.e1, bellLevel * v.e2) * v.hammer < silence) v.active = false;
    }

    const auto onePole = [](double frequency, double sampleRate) { const auto g = std::tan(pi * frequency / sampleRate); return g / (1 + g); };
    const double bassG = onePole(bassCorner, rate), trebleG = onePole(std::min(trebleCorner, rate * .45), rate);
    const double bassAmount = dbToGain(s[bass]) - 1, trebleAmount = dbToGain(s[treble]) - 1;
    const double depth = std::clamp((double)s[tremDepth], 0.0, 100.0) / 100, lfoStep = 2 * pi * s[tremRate] / rate;
    const bool panMode = s[tremMode] < .5f;
    const double k = dbToGain(s[drive]) - 1, driveNorm = k > 1e-6 ? 1 / std::tanh(k) : 1;
    const double output = dbToGain(s[gain]);
    float blockPeak = 0;
    for (int n = 0; n < frames; ++n) {
        double x = 0;
        for (int j = 0; j < 2; ++j) {
            historyAt = (historyAt + 1) % firTaps;
            history[historyAt] = history[historyAt + firTaps] = mono[(size_t)(n * 2 + j)];
        }
        const double* window = history.data() + historyAt + 1;   // oldest .. newest
        for (int t = 0; t < firTaps; ++t) x += fir[(size_t)t] * window[t];
        // shelves (TPT one-pole): bass = x + (G - 1) LP200(x), treble = y + (G - 1) HP2k(y)
        double v = (x - bassState) * bassG, low = v + bassState;
        bassState = low + v;
        double y = x + bassAmount * low;
        v = (y - trebleState) * trebleG;
        const double low2 = v + trebleState;
        trebleState = low2 + v;
        y += trebleAmount * (y - low2);
        double l = y, r = y;
        if (depth > 0) {
            const double lfo = std::sin(lfoPhase);
            if (panMode) {
                const double angle = (depth * lfo + 1) * pi / 4;
                l = y * std::cos(angle) * 1.4142135623730951;
                r = y * std::sin(angle) * 1.4142135623730951;
            } else {
                l = r = y * (1 - depth * (1 - lfo) / 2);
            }
        }
        lfoPhase += lfoStep;
        if (lfoPhase >= 2 * pi) lfoPhase -= 2 * pi;
        if (k > 1e-6) { l = std::tanh(k * l) * driveNorm; r = std::tanh(k * r) * driveNorm; }
        left[n] = (float)(l * output);
        right[n] = (float)(r * output);
        blockPeak = std::max({blockPeak, std::abs(left[n]), std::abs(right[n])});
    }
    lastPeak = blockPeak;
}
}
