// Granular engine for afm_granular (see GranularDSP.h for the sources and laws).
#include "GranularDSP.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <map>

namespace afm::granular {
namespace {
constexpr double pi = 3.141592653589793;
constexpr double silence = 1.0e-5;

constexpr std::array<ParameterSpec, parameterCount> specs{{
    {"source", "音源", 0, 6, 2, 1, "", "正弦|扫频|弦乐|人声|钟|风|导入"},
    {"position", "位置", 0, 100, 30, 0, "%"},
    {"scan", "扫描速度", -100, 100, 0, 0, "%/s"},
    {"spray", "随机位置", 0, 100, 10, 0, "%"},
    {"size", "颗粒长度", 5, 1000, 120, 0, "ms"},
    {"density", "密度", 1, 200, 24, 0, "/s"},
    {"jitter", "时间抖动", 0, 100, 30, 0, "%"},
    {"shape", "窗形", 0, 100, 100, 0, "%"},
    {"pitch", "移调", -24, 24, 0, 0, "st"},
    {"detune", "随机音高", 0, 100, 10, 0, "cent"},
    {"spread", "声像展开", 0, 100, 50, 0, "%"},
    {"attack", "起音", 1, 5000, 300, 0, "ms"},
    {"release", "释放", 10, 10000, 1500, 0, "ms"},
    {"velocity", "力度灵敏度", 0, 3, 1, 0, "×"},
    {"tone", "音色", -12, 12, 0, 0, "dB"},
    {"gain", "总音量", -48, 12, -12, 0, "dB"},
}};

const std::map<std::string, int, std::less<>>& ids() {
    static const auto map = [] {
        std::map<std::string, int, std::less<>> result;
        for (int i = 0; i < parameterCount; ++i) result[specs[(size_t)i].id] = i;
        return result;
    }();
    return map;
}
inline double dbToGain(double db) { return std::pow(10.0, db / 20.0); }
uint64_t splitmix(uint64_t& state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
inline double uniform(uint64_t& state) { return (double)(splitmix(state) >> 11) * (1.0 / 9007199254740992.0); }
/** Cubic Hermite read of a looping buffer at a fractional index. */
inline double readLoop(const std::vector<float>& s, double index) {
    const auto n = (long long)s.size();
    const auto i = (long long)std::floor(index);
    const double f = index - (double)i;
    double y0, y1, y2, y3;
    if (i >= 1 && i + 2 < n) {   // the common case: no wrap
        const float* p = s.data() + (i - 1);
        y0 = p[0]; y1 = p[1]; y2 = p[2]; y3 = p[3];
    } else {
        const auto at = [&](long long k) { k %= n; if (k < 0) k += n; return (double)s[(size_t)k]; };
        y0 = at(i - 1); y1 = at(i); y2 = at(i + 1); y3 = at(i + 2);
    }
    const double c1 = .5 * (y2 - y0), c2 = y0 - 2.5 * y1 + 2 * y2 - .5 * y3, c3 = .5 * (y3 - y0) + 1.5 * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}
void normalise(std::vector<float>& s, double to) {
    float top = 0;
    for (const auto v : s) top = std::max(top, std::abs(v));
    if (top > 0) for (auto& v : s) v = (float)(v / top * to);
}
/** One period of a band-limited waveform with harmonic levels level(k), k f0 below `ceiling` Hz. */
template <typename Level> std::vector<double> period(double f0, double ceiling, Level level, int points = 4096) {
    std::vector<double> table((size_t)points, 0.0);
    for (int k = 1; k * f0 < ceiling; ++k) {
        const double a = level(k);
        for (int i = 0; i < points; ++i) table[(size_t)i] += a * std::sin(2 * pi * k * i / points);
    }
    return table;
}
inline double readPeriod(const std::vector<double>& table, double phase) {   // phase in cycles
    const double x = (phase - std::floor(phase)) * (double)table.size();
    const auto i = (size_t)x;
    const double f = x - (double)i;
    return table[i] * (1 - f) + table[(i + 1) % table.size()] * f;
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
const char* sourceName(int s) {
    switch (s) {
        case sine: return "正弦"; case sweep: return "扫频"; case strings: return "弦乐"; case voice: return "人声";
        case bell: return "钟"; case wind: return "风"; default: return "导入";
    }
}
double tukey(double x, double alpha) noexcept {
    if (x <= 0 || x >= 1) return 0;
    if (alpha <= 1e-9) return 1;
    const double edge = alpha / 2;
    if (x < edge) return .5 * (1 - std::cos(pi * x / edge));
    if (x > 1 - edge) return .5 * (1 - std::cos(pi * (1 - x) / edge));
    return 1;
}

std::vector<float> builtinSource(int which, double rate) {
    const auto n = (size_t)std::lround(builtinSeconds * rate);
    std::vector<float> s(n, 0.0f);
    switch (which) {
        case sine:
            for (size_t i = 0; i < n; ++i) s[i] = (float)std::sin(2 * pi * rootHz * (double)i / rate);
            break;
        case sweep: {
            const double k = std::log(sweepRatio) / builtinSeconds;   // f(t) = f_low e^(k t)
            for (size_t i = 0; i < n; ++i) {
                const double t = (double)i / rate;
                s[i] = (float)std::sin(2 * pi * sweepLowHz * (std::exp(k * t) - 1) / k);
            }
            break;
        }
        case strings: {
            const auto saw = period(rootHz, std::min(10000.0, .45 * rate), [](int k) { return 1.0 / k; });
            constexpr std::array<double, 7> cents{-14, -9, -4, 0, 4, 9, 14};
            constexpr std::array<double, 7> offsets{.0, .31, .62, .17, .83, .45, .71};
            for (size_t i = 0; i < n; ++i) {
                const double t = (double)i / rate;
                double v = 0;
                for (size_t j = 0; j < cents.size(); ++j)
                    v += readPeriod(saw, rootHz * std::exp2(cents[j] / 1200) * t + offsets[j]) * (.85 + .15 * std::sin(2 * pi * (.13 + .05 * j) * t + j));
                s[i] = (float)v;
            }
            break;
        }
        case voice: {
            const auto pulse = period(rootHz, std::min(5000.0, .45 * rate), [](int k) { return std::pow((double)k, -1.5); });
            // formants (Hz) of a, e, i, o, u; the vowel morphs along the buffer
            constexpr std::array<std::array<double, 3>, 5> vowels{{{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}}};
            constexpr std::array<double, 3> widths{80, 100, 120}, levels{1, .6, .3};
            std::array<std::array<double, 2>, 3> state{};
            for (size_t i = 0; i < n; ++i) {
                const double u = (double)i / (double)n * 4, f = u - std::floor(u);
                const auto lo = std::min<size_t>(4, (size_t)u), hi = std::min<size_t>(4, lo + 1);
                const double x = readPeriod(pulse, rootHz * (double)i / rate);
                double y = 0;
                for (size_t m = 0; m < 3; ++m) {   // two-pole resonators, unity peak gain (approximately)
                    const double fc = vowels[lo][m] * (1 - f) + vowels[hi][m] * f;
                    const double r = std::exp(-pi * widths[m] / rate), c = 2 * r * std::cos(2 * pi * fc / rate);
                    const double out = (1 - r) * x + c * state[m][0] - r * r * state[m][1];
                    state[m][1] = state[m][0]; state[m][0] = out;
                    y += levels[m] * out;
                }
                s[i] = (float)y;
            }
            break;
        }
        case bell: {
            constexpr std::array<std::array<double, 3>, 7> partials{{{.5, .45, 3}, {1, 1, 2.2}, {1.2, .7, 1.6}, {1.5, .5, 1.3}, {2, .8, 1.1}, {2.5, .35, .8}, {3, .25, .6}}};
            for (size_t i = 0; i < n; ++i) {
                const double t = std::fmod((double)i / rate, 1.0);
                double v = 0;
                for (const auto& p : partials) v += p[1] * std::exp(-6.907755 * t / p[2]) * std::sin(2 * pi * p[0] * rootHz * t);
                s[i] = (float)v;
            }
            break;
        }
        case wind: {
            uint64_t seed = 0x57494E44ull;
            double ic1 = 0, ic2 = 0;
            for (size_t i = 0; i < n; ++i) {
                const double t = (double)i / rate;
                const double fc = 300 * std::pow(10.0, .5 - .5 * std::cos(2 * pi * t / builtinSeconds));   // 300 Hz -> 3 kHz -> 300 Hz
                const double g = std::tan(pi * std::min(fc, .45 * rate) / rate), k = 1 / 4.0;
                const double a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
                const double x = 2 * uniform(seed) - 1;
                const double v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
                ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
                s[i] = (float)(k * v1);
            }
            break;
        }
        default: break;
    }
    normalise(s, .5);
    return s;
}

std::vector<float> resampleSource(const std::vector<std::vector<float>>& channels, double fromRate, double toRate) {
    if (channels.empty() || channels.front().empty() || !(fromRate > 0) || !(toRate > 0)) return {};
    const size_t inLength = std::min(channels.front().size(), (size_t)(maxLoadedSeconds * fromRate));
    std::vector<float> mono(inLength, 0.0f);
    for (const auto& c : channels)
        for (size_t i = 0; i < inLength && i < c.size(); ++i) mono[i] += c[i] / (float)channels.size();
    if (std::abs(fromRate - toRate) < 1e-9) return mono;
    const double step = fromRate / toRate;
    const auto outLength = (size_t)std::floor((double)(inLength - 1) / step) + 1;
    std::vector<float> out(outLength);
    const auto at = [&](long long k) { return (double)mono[(size_t)std::clamp<long long>(k, 0, (long long)inLength - 1)]; };
    for (size_t j = 0; j < outLength; ++j) {
        const double x = (double)j * step;
        const auto i = (long long)std::floor(x);
        const double f = x - (double)i, y0 = at(i - 1), y1 = at(i), y2 = at(i + 1), y3 = at(i + 2);
        const double c1 = .5 * (y2 - y0), c2 = y0 - 2.5 * y1 + 2 * y2 - .5 * y3, c3 = .5 * (y3 - y0) + 1.5 * (y1 - y2);
        out[j] = (float)(((c3 * f + c2) * f + c1) * f + y1);
    }
    return out;
}

struct GranularEngine::Voice {
    bool active = false, keyDown = false, sustained = false, releasing = false;
    int note = 0;
    uint64_t order = 0, seed = 0;
    double hammer = 1, env = 0, countdown = 0, elapsed = 0;
};
struct GranularEngine::Grain {
    bool active = false;
    int voice = 0, delay = 0;
    double index = 0, step = 1, age = 0, length = 1, left = 1, right = 1, pan = 0;
};

GranularEngine::GranularEngine() : voices(polyphony), grainPool(maxGrains) {}
GranularEngine::~GranularEngine() = default;

void GranularEngine::prepare(double sampleRate) {
    const double wanted = sampleRate > 0 ? sampleRate : 48000;
    if (wanted != rate || builtins[0].empty()) {
        rate = wanted;
        for (int s = 0; s < loaded; ++s) builtins[(size_t)s] = builtinSource(s, rate);
    }
    reset();
}
void GranularEngine::reset() noexcept {
    for (auto& v : voices) v = Voice{};
    for (auto& g : grainPool) g = Grain{};
    toneState.fill(0);
    pedalDown = false;
    lastPeak = 0;
    age = 0;
}
void GranularEngine::setLoaded(std::shared_ptr<const SourceBuffer> buffer) noexcept { loadedBuffer.store(std::move(buffer)); }
std::shared_ptr<const SourceBuffer> GranularEngine::loadedSource() const noexcept { return loadedBuffer.load(); }

const std::vector<float>& GranularEngine::sourceFor(const Settings& s) const noexcept {
    static const std::vector<float> empty;
    const int which = std::clamp((int)std::lround(s[source]), 0, (int)loaded);
    if (which == loaded) return playing ? playing->samples : empty;
    return builtins[(size_t)which];
}

void GranularEngine::noteOn(int note, float velocity, const Settings& s) noexcept {
    if (note < 0 || note > 127) return;
    if (velocity <= 0) { noteOff(note); return; }
    Voice* slot = nullptr;
    for (auto& v : voices) if (!v.active) { slot = &v; break; }
    if (!slot)   // all 16 busy: take the oldest released note, else the oldest
        for (auto& v : voices)
            if (!slot || (v.releasing && !slot->releasing) || (v.releasing == slot->releasing && v.order < slot->order)) slot = &v;
    const int index = (int)(slot - voices.data());
    for (auto& g : grainPool) if (g.active && g.voice == index) g.active = false;
    const double v = std::clamp((double)velocity, 0.0, 1.0), sensitivity = s[Parameter::velocity];
    *slot = Voice{};
    slot->active = slot->keyDown = true;
    slot->note = note;
    slot->order = ++age;
    slot->seed = 0xA5A5A5A5ull ^ (slot->order * 0x100000001B3ull) ^ (uint64_t)note;
    slot->hammer = sensitivity <= 0 ? 1.0 : std::pow(v, sensitivity);
}
void GranularEngine::noteOff(int note) noexcept {
    for (auto& v : voices)
        if (v.active && v.keyDown && v.note == note) { v.keyDown = false; v.sustained = pedalDown; if (!pedalDown) v.releasing = true; }
}
void GranularEngine::sustain(bool down) noexcept {
    pedalDown = down;
    if (!down) for (auto& v : voices) if (v.active && v.sustained) { v.sustained = false; v.releasing = true; }
}
void GranularEngine::allNotesOff() noexcept {
    pedalDown = false;
    for (auto& v : voices) if (v.active) { v.keyDown = v.sustained = false; v.releasing = true; }
}
int GranularEngine::activeVoices() const noexcept {
    return (int)std::count_if(voices.begin(), voices.end(), [](const Voice& v) { return v.active; });
}
int GranularEngine::activeGrains() const noexcept {
    return (int)std::count_if(grainPool.begin(), grainPool.end(), [](const Grain& g) { return g.active; });
}
std::vector<std::pair<int, float>> GranularEngine::sounding() const {
    std::vector<std::pair<int, float>> result;
    for (const auto& v : voices) if (v.active) result.emplace_back(v.note, (float)std::clamp(v.env * v.hammer, 0.0, 1.0));
    std::sort(result.begin(), result.end());
    return result;
}
std::vector<std::array<float, 3>> GranularEngine::grains(const Settings& s) const {
    std::vector<std::array<float, 3>> result;
    const double length = std::max<double>(1, (double)sourceFor(s).size());
    for (const auto& g : grainPool) {
        if (!g.active || result.size() >= 64) continue;
        result.push_back({(float)(g.index / length), (float)g.step, (float)std::clamp(g.pan, -1.0, 1.0)});
    }
    return result;
}
std::vector<std::pair<float, float>> GranularEngine::overview(const Settings& s, int points) const {
    // message thread: the loaded buffer through its atomic, never the audio thread's copy
    const auto held = loadedBuffer.load();
    static const std::vector<float> empty;
    const int which = std::clamp((int)std::lround(s[source]), 0, (int)loaded);
    const auto& src = which == loaded ? (held ? held->samples : empty) : builtins[(size_t)which];
    std::vector<std::pair<float, float>> result;
    if (src.empty() || points <= 0) return result;
    for (int c = 0; c < points; ++c) {
        const auto from = src.size() * (size_t)c / (size_t)points, to = std::max(from + 1, src.size() * (size_t)(c + 1) / (size_t)points);
        float lo = 0, hi = 0;
        for (size_t i = from; i < to && i < src.size(); ++i) { lo = std::min(lo, src[i]); hi = std::max(hi, src[i]); }
        result.emplace_back(lo, hi);
    }
    return result;
}
double GranularEngine::sourceSeconds(const Settings& s) const {
    const int which = std::clamp((int)std::lround(s[source]), 0, (int)loaded);
    if (which != loaded) return (double)builtins[(size_t)which].size() / rate;
    const auto held = loadedBuffer.load();
    return held ? (double)held->samples.size() / rate : 0.0;
}

void GranularEngine::render(float* left, float* right, int frames, const Settings& s) noexcept {
    if (frames <= 0) return;
    std::fill(left, left + frames, 0.0f);
    std::fill(right, right + frames, 0.0f);
    playing = loadedBuffer.load();
    const auto& src = sourceFor(s);
    const double length = (double)src.size();
    const double sizeSeconds = std::clamp((double)s[size], 5.0, 1000.0) * .001, density = std::clamp((double)s[Parameter::density], 1.0, 200.0);
    const double interval = rate / density, jitterAmount = std::clamp((double)s[jitter], 0.0, 100.0) / 100;
    const double alpha = std::clamp((double)s[shape], 0.0, 100.0) / 100;
    const double normal = 1 / std::sqrt(std::max(1.0, density * sizeSeconds));
    const double attackStep = 1 / std::max(1.0, s[attack] * .001 * rate);
    const double releaseStep = std::pow(10.0, -3.0 / std::max(1.0, s[release] * .001 * rate));
    const double spreadAmount = std::clamp((double)s[spread], 0.0, 100.0) / 100, sprayAmount = std::clamp((double)s[spray], 0.0, 100.0) / 100;
    const double detuneCents = std::clamp((double)s[detune], 0.0, 100.0);
    // per voice: the envelope for each sample of the block, and grains spawned on their exact sample
    thread_local std::vector<float> envelopes;
    envelopes.assign((size_t)polyphony * (size_t)frames, 0.0f);
    for (int vi = 0; vi < polyphony; ++vi) {
        auto& v = voices[(size_t)vi];
        if (!v.active) continue;
        float* env = envelopes.data() + (size_t)vi * (size_t)frames;
        for (int i = 0; i < frames && v.active; ++i) {
            if (v.releasing) v.env *= releaseStep;
            else v.env = std::min(1.0, v.env + attackStep);
            env[i] = (float)(v.env * v.hammer);
            if (v.releasing && v.env * v.hammer < silence) { v.active = false; break; }
            v.countdown -= 1;
            while (v.countdown <= 0 && length > 4) {
                v.countdown += interval * (1 + jitterAmount * (uniform(v.seed) - .5));
                Grain* g = nullptr;
                for (auto& candidate : grainPool) if (!candidate.active) { g = &candidate; break; }
                const double uSpray = uniform(v.seed), uPitch = uniform(v.seed), uPan = uniform(v.seed);
                if (!g) continue;   // the cloud is full: skip this grain
                const double t = v.elapsed / rate;
                double centre = std::clamp((double)s[position], 0.0, 100.0) / 100 + s[scan] / 100.0 * t + sprayAmount * (uSpray - .5);
                centre -= std::floor(centre);
                const double step = std::exp2((v.note - 60 + s[pitch]) / 12.0 + detuneCents * (uPitch - .5) / 1200.0);
                const double grainLength = std::max(2.0, sizeSeconds * rate);
                const double pan = spreadAmount * (2 * uPan - 1), angle = (pan + 1) * pi / 4;
                *g = Grain{};
                g->active = true;
                g->voice = vi;
                g->delay = i;
                g->step = step;
                g->length = grainLength;
                g->index = centre * length - grainLength * step / 2;
                g->left = std::cos(angle) * 1.4142135623730951;
                g->right = std::sin(angle) * 1.4142135623730951;
                g->pan = pan;
            }
            v.elapsed += 1;
        }
    }
    // the window as a 1024-point table for this block's taper (linear interpolation: far below the grain's own detail)
    thread_local std::array<float, 1026> window;
    for (size_t k = 0; k < 1025; ++k) window[k] = (float)tukey((double)k / 1024, alpha);
    window[0] = 0; window[1024] = 0; window[1025] = 0;
    for (auto& g : grainPool) {
        if (!g.active) continue;
        const float* env = envelopes.data() + (size_t)g.voice * (size_t)frames;
        const double toTable = 1024.0 / g.length;
        for (int i = g.delay; i < frames; ++i) {
            const double at = (g.age + .5) * toTable;
            const auto k = (size_t)at;
            const double w = k >= 1024 ? 0.0 : window[k] + (at - (double)k) * (window[k + 1] - window[k]);
            const double x = readLoop(src, g.index) * w * normal * env[i];
            left[i] += (float)(x * g.left);
            right[i] += (float)(x * g.right);
            g.index += g.step;
            if (g.index >= length) g.index -= length;
            g.age += 1;
            if (g.age >= g.length) { g.active = false; break; }
        }
        g.delay = 0;
        if (g.active && !voices[(size_t)g.voice].active) g.active = false;
    }
    const double toneAmount = dbToGain(s[tone]) - 1, output = dbToGain(s[gain]);
    const double toneG = [&] { const auto t = std::tan(pi * std::min(toneCorner, .45 * rate) / rate); return t / (1 + t); }();
    float blockPeak = 0;
    for (int i = 0; i < frames; ++i)
        for (int c = 0; c < 2; ++c) {
            float& sample = c == 0 ? left[i] : right[i];
            double y = sample;
            const double vv = (y - toneState[(size_t)c]) * toneG, low = vv + toneState[(size_t)c];
            toneState[(size_t)c] = low + vv;
            y += toneAmount * (y - low);
            sample = (float)(y * output);
            blockPeak = std::max(blockPeak, std::abs(sample));
        }
    lastPeak = blockPeak;
}
}
