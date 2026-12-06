// Drum synthesiser engine for afm_drumsynth (see DrumSynthDSP.h for the models and laws).
#include "DrumSynthDSP.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>

namespace afm::drumsynth {
namespace {
constexpr double twoPi = 6.283185307179586;
constexpr float silence = 1.0e-5f;            // -100 dB: a hit ends below this
constexpr double clickT60 = .020, burstT60 = .009, burstSpacing = .011;  // seconds
constexpr int burstCount = 3;
// TR-808 hi-hat oscillator frequencies (205.3, 304.4, 369.6, 522.7, 540, 800 Hz) as ratios of the lowest.
constexpr std::array<double, 6> hatRatios{1.0, 1.482708, 1.800292, 2.546030, 2.630297, 3.896736};
constexpr int voiceCount = 32;

struct DrumInfo { const char* id; const char* name; int note; float pitchMin, pitchMax, pitch, sweep, sweepTime, decay, tone, noise, pan; };
constexpr std::array<DrumInfo, drumCount> drums{{
    {"kick", "底鼓", 36, 30, 150, 52, 24, 35, 500, 4000, 8, 0},
    {"snare", "军鼓", 38, 100, 400, 190, 6, 15, 240, 3000, 60, 0},
    {"clap", "拍手", 39, 500, 4000, 1100, 0, 10, 320, 6000, 55, -.1f},
    {"hatClosed", "闭镲", 42, 100, 900, 205, 0, 10, 60, 7000, 35, .15f},
    {"hatOpen", "开镲", 46, 100, 900, 205, 0, 10, 480, 7000, 35, .15f},
    {"tomLow", "低嗵鼓", 41, 40, 300, 90, 8, 60, 480, 2500, 10, -.25f},
    {"tomMid", "中嗵鼓", 45, 40, 300, 130, 8, 55, 420, 2500, 10, 0},
    {"tomHigh", "高嗵鼓", 48, 40, 300, 180, 8, 50, 360, 2500, 10, .25f},
}};
struct FieldInfo { const char* suffix; const char* name; const char* unit; };
constexpr std::array<FieldInfo, fieldCount> fields{{
    {"Level", "音量", "dB"}, {"Pan", "声像", ""}, {"Pitch", "音高", "Hz"}, {"Sweep", "扫频", "st"}, {"SweepTime", "扫频时间", "ms"},
    {"Decay", "衰减", "ms"}, {"Tone", "音色", "Hz"}, {"Noise", "噪声", "%"}, {"Drive", "推动", "dB"},
}};

struct Table {
    std::vector<std::string> strings;   // owns the generated ids and names (stable: reserved up front)
    std::vector<ParameterSpec> specs;
    std::map<std::string, int, std::less<>> byId;
    Settings defaults{};
};
const Table& table() {
    static const Table built = [] {
        Table t;
        t.strings.reserve(parameterCount * 2);
        const auto keep = [&](std::string s) { t.strings.push_back(std::move(s)); return t.strings.back().c_str(); };
        t.specs.push_back({"gain", "总音量", -48, 12, -3, 0, "dB"});
        t.specs.push_back({"velocity", "力度灵敏度", 0, 2, 1, 0, "×"});
        t.specs.push_back({"choke", "闭镲切断开镲", 0, 1, 1, 1, "", "关|开"});
        t.specs.push_back({"tune", "总音高", -12, 12, 0, 0, "st"});
        for (const auto& d : drums) {
            const auto name = [&](const FieldInfo& f) { return keep(std::string(d.name) + " " + f.name); };
            const auto id = [&](const FieldInfo& f) { return keep(std::string(d.id) + f.suffix); };
            t.specs.push_back({id(fields[level]), name(fields[level]), -48, 6, 0, 0, "dB"});
            t.specs.push_back({id(fields[pan]), name(fields[pan]), -1, 1, d.pan});
            t.specs.push_back({id(fields[pitch]), name(fields[pitch]), d.pitchMin, d.pitchMax, d.pitch, 0, "Hz"});
            t.specs.push_back({id(fields[sweep]), name(fields[sweep]), 0, 48, d.sweep, 0, "st"});
            t.specs.push_back({id(fields[sweepTime]), name(fields[sweepTime]), 1, 500, d.sweepTime, 0, "ms"});
            t.specs.push_back({id(fields[decay]), name(fields[decay]), 10, 4000, d.decay, 0, "ms"});
            t.specs.push_back({id(fields[tone]), name(fields[tone]), 100, 16000, d.tone, 0, "Hz"});
            t.specs.push_back({id(fields[noise]), name(fields[noise]), 0, 100, d.noise, 0, "%"});
            t.specs.push_back({id(fields[drive]), name(fields[drive]), 0, 30, 0, 0, "dB"});
        }
        for (size_t i = 0; i < t.specs.size(); ++i) { t.byId[t.specs[i].id] = (int)i; t.defaults[i] = t.specs[i].initial; }
        return t;
    }();
    return built;
}

// Zavalishin TPT state-variable filter; outputs low/band/high-pass, band-pass normalised to 0 dB at the centre.
struct Svf {
    double k = 1.41421356, a1 = 0, a2 = 0, a3 = 0, s1 = 0, s2 = 0;
    void set(double frequency, double q, double rate) noexcept {
        const auto g = std::tan(3.141592653589793 * std::clamp(frequency, 10.0, rate * .45) / rate);
        k = 1 / std::max(.05, q);
        a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    enum Mode { low, band, high };
    double process(double x, Mode mode) noexcept {
        const auto v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
        s1 = 2 * v1 - s1; s2 = 2 * v2 - s2;
        return mode == low ? v2 : mode == band ? k * v1 : x - k * v1 - v2;
    }
};

inline double polyBlep(double t, double dt) noexcept {
    if (t < dt) { t /= dt; return t + t - t * t - 1; }
    if (t > 1 - dt) { t = (t - 1) / dt; return t * t + t + t + 1; }
    return 0;
}
inline float t60Step(double seconds, double rate) { return (float)std::pow(10.0, -3.0 / std::max(1.0, seconds * rate)); }
}

std::span<const ParameterSpec> parameterSpecs() { return table().specs; }
const Settings& defaultSettings() { return table().defaults; }
int parameterIndex(std::string_view id) {
    const auto& map = table().byId;
    const auto found = map.find(id);
    return found == map.end() ? -1 : found->second;
}
const char* drumId(int drum) { return drum >= 0 && drum < drumCount ? drums[(size_t)drum].id : ""; }
const char* drumName(int drum) { return drum >= 0 && drum < drumCount ? drums[(size_t)drum].name : ""; }
int noteForDrum(int drum) { return drum >= 0 && drum < drumCount ? drums[(size_t)drum].note : -1; }
int drumForNote(int note) {
    switch (note) {
        case 35: case 36: return kick;
        case 38: case 40: return snare;
        case 39: return clap;
        case 42: case 44: return hatClosed;
        case 46: return hatOpen;
        case 41: case 43: return tomLow;
        case 45: case 47: return tomMid;
        case 48: case 50: return tomHigh;
        default: return -1;
    }
}
bool usesField(int drum, Field field) {
    const bool hat = drum == hatClosed || drum == hatOpen;
    if (field == sweep || field == sweepTime) return drum != clap && !hat;
    return true;
}

struct DrumEngine::Voice {
    bool active = false;
    int drum = 0;
    uint64_t age = 0;
    int64_t n = 0;                       // samples since the hit
    double phase[6]{}, phase2 = 0;
    double f0 = 100, sweepOctaves = 0, sweepTau = 1;  // body pitch law (tau in samples)
    float amp = 1, ampStep = 1;          // main envelope (T60 = decay)
    float click = 0, clickStep = 1;      // kick click envelope
    float burst = 0, tail = 0, burstStep = 1, tailStep = 1;  // clap
    int burstsDone = 0;
    float noiseMix = 0, drive = 1, driveNorm = 1, gainLeft = 0, gainRight = 0;
    float fade = 1, fadeStep = 0;        // choke / re-hit fade-out
    uint32_t rng = 1;
    Svf filter, post;
    float white() noexcept {             // xorshift32, uniform in [-1, 1)
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float)((double)rng / 2147483648.0 - 1.0);
    }
};

DrumEngine::DrumEngine() : voices(voiceCount) {}
DrumEngine::~DrumEngine() = default;
void DrumEngine::prepare(double sampleRate) { rate = sampleRate; reset(); }
void DrumEngine::reset() noexcept {
    for (auto& v : voices) v = Voice{};
    hitCount.fill(0); drumLevel.fill(0); lastPeak = 0; age = 0;
}
int DrumEngine::activeVoices() const noexcept { return (int)std::count_if(voices.begin(), voices.end(), [](const Voice& v) { return v.active; }); }

void DrumEngine::noteOn(int note, float velocityValue, const Settings& s) noexcept {
    const auto drum = drumForNote(note);
    if (drum >= 0) trigger(drum, velocityValue, s);
}

void DrumEngine::trigger(int drum, float velocityValue, const Settings& s) noexcept {
    if (drum < 0 || drum >= drumCount || velocityValue <= 0) return;
    const auto field = [&](Field f) { return s[(size_t)index((Drum)drum, f)]; };
    // Re-hit: the drum's ringing hits fade out over 3 ms; a closed hat chokes the open hat over 5 ms.
    for (auto& v : voices) {
        if (!v.active || v.fadeStep > 0) continue;
        if (v.drum == drum) v.fadeStep = (float)(1.0 / std::max(1.0, .003 * rate));
        else if (drum == hatClosed && v.drum == hatOpen && s[choke] >= .5f) v.fadeStep = (float)(1.0 / std::max(1.0, .005 * rate));
    }
    auto* slot = &voices[0];
    for (auto& v : voices) {
        if (!v.active) { slot = &v; break; }
        if (v.age < slot->age) slot = &v;
    }
    auto& v = *slot;
    v = Voice{};
    v.active = true; v.drum = drum; v.age = ++age;
    v.rng = 0x9E3779B9u ^ ((uint32_t)drum * 0x85EBCA6Bu) ^ ((++hitCount[(size_t)drum]) * 0xC2B2AE35u);
    if (v.rng == 0) v.rng = 1;
    const auto tuneRatio = std::exp2(s[tune] / 12.0);
    v.f0 = field(pitch) * tuneRatio;
    v.sweepOctaves = usesField(drum, sweep) ? field(sweep) / 12.0 : 0.0;
    v.sweepTau = std::max(1.0, field(sweepTime) * .001 * rate);
    v.ampStep = t60Step(field(decay) * .001, rate);
    v.noiseMix = std::clamp(field(noise) / 100.0f, 0.0f, 1.0f);
    v.drive = (float)std::pow(10.0, field(drive) / 20.0);
    v.driveNorm = std::tanh(v.drive);   // full scale stays full scale
    const auto toneHz = (double)field(tone);
    switch (drum) {
        case kick: v.filter.set(toneHz, .70710678, rate); v.click = 1; v.clickStep = t60Step(clickT60, rate); break;
        case snare: v.filter.set(toneHz, .70710678, rate); break;
        case clap:
            v.filter.set(v.f0, 2.0, rate); v.post.set(toneHz, .70710678, rate);
            v.amp = 0; v.burst = 1; v.burstsDone = 1; v.burstStep = t60Step(burstT60, rate); v.tailStep = v.ampStep;
            break;
        case hatClosed: case hatOpen: v.filter.set(toneHz, .70710678, rate); break;
        default: v.filter.set(toneHz, .70710678, rate); break;  // toms: low-passed noise skin
    }
    const auto velocityGain = std::pow(std::clamp(velocityValue, 0.0f, 1.0f), 2.0f * std::max(0.0f, s[velocity]));
    const auto levelGain = std::pow(10.0f, field(level) / 20.0f) * velocityGain;
    const auto p = std::clamp(field(pan), -1.0f, 1.0f);
    v.gainLeft = levelGain * std::sqrt(std::min(1.0f, 1 - p));
    v.gainRight = levelGain * std::sqrt(std::min(1.0f, 1 + p));
}

void DrumEngine::render(float* left, float* right, int frames, const Settings& s) noexcept {
    std::fill(left, left + frames, 0.0f);
    std::fill(right, right + frames, 0.0f);
    const auto master = std::pow(10.0f, s[gain] / 20.0f);
    drumLevel.fill(0);
    const auto burstGap = (int64_t)std::llround(burstSpacing * rate);
    for (auto& v : voices) {
        if (!v.active) continue;
        const bool body = v.drum == kick || v.drum == snare || v.drum >= tomLow;
        const bool hat = v.drum == hatClosed || v.drum == hatOpen;
        for (int i = 0; i < frames; ++i) {
            double x = 0;
            const auto noiseValue = (double)v.white();
            if (body) {
                const auto f = v.f0 * std::exp2(v.sweepOctaves * std::exp(-(double)v.n / v.sweepTau));
                v.phase[0] += f / rate; v.phase[0] -= std::floor(v.phase[0]);
                double tone = std::sin(twoPi * v.phase[0]);
                if (v.drum == snare) {
                    v.phase2 += 1.84 * f / rate; v.phase2 -= std::floor(v.phase2);
                    tone = (tone + .5 * std::sin(twoPi * v.phase2)) / 1.5;
                }
                if (v.drum == kick) {
                    x = (1 - v.noiseMix) * tone * v.amp + v.noiseMix * v.filter.process(noiseValue, Svf::high) * v.click;
                    v.click *= v.clickStep;
                } else {
                    const auto skin = v.filter.process(noiseValue, v.drum == snare ? Svf::high : Svf::low);
                    x = ((1 - v.noiseMix) * tone + v.noiseMix * skin) * v.amp;
                }
                v.amp *= v.ampStep;
            } else if (hat) {
                double metal = 0;
                for (size_t k = 0; k < hatRatios.size(); ++k) {
                    const auto dt = v.f0 * hatRatios[k] / rate;
                    auto& ph = v.phase[k];
                    double square = ph < .5 ? 1.0 : -1.0;
                    square += polyBlep(ph, dt);
                    auto shifted = ph + .5; shifted -= std::floor(shifted);
                    square -= polyBlep(shifted, dt);
                    metal += square;
                    ph += dt; ph -= std::floor(ph);
                }
                metal /= (double)hatRatios.size();
                x = v.filter.process((1 - v.noiseMix) * metal + v.noiseMix * noiseValue, Svf::high) * v.amp;
                v.amp *= v.ampStep;
            } else {  // clap: bursts 11 ms apart, then the tail
                if (v.burstsDone < burstCount && v.n == burstGap * v.burstsDone) { v.burst = 1; ++v.burstsDone; }
                if (v.burstsDone == burstCount && v.n == burstGap * (burstCount - 1)) v.tail = v.noiseMix;
                const auto band = v.filter.process(noiseValue, Svf::band);
                x = v.post.process(band * (v.burst + v.tail), Svf::low);
                v.burst *= v.burstStep; v.tail *= v.tailStep;
                v.amp = std::max(v.burst, v.tail);
            }
            if (v.drive > 1.0001f) x = std::tanh(v.drive * x) / v.driveNorm;
            x *= v.fade;
            if (v.fadeStep > 0) v.fade = std::max(0.0f, v.fade - v.fadeStep);
            left[i] += (float)x * v.gainLeft;
            right[i] += (float)x * v.gainRight;
            ++v.n;
            const bool clapPending = v.drum == clap && v.burstsDone < burstCount;
            const auto envelope = std::max(v.amp, v.click);
            if ((!clapPending && envelope < silence) || v.fade <= 0) { v.active = false; break; }
        }
        if (v.active) drumLevel[(size_t)v.drum] = std::max(drumLevel[(size_t)v.drum], std::max(v.amp, v.click) * v.fade);
    }
    float blockPeak = 0;
    for (int i = 0; i < frames; ++i) {
        left[i] *= master; right[i] *= master;
        blockPeak = std::max({blockPeak, std::abs(left[i]), std::abs(right[i])});
    }
    lastPeak = blockPeak;
}
}
