// Tonewheel organ engine for afm_organ (see OrganDSP.h for the models and laws).
#include "OrganDSP.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace afm::organ {
namespace {
constexpr double pi = 3.141592653589793, twoPi = 2 * pi;
constexpr double busbar = .25;                    // amplitude of one wheel through a drawbar at 8
constexpr double clickSpread = .003, clickRamp = .005, leakRamp = .005;   // seconds
constexpr double rotorLead = 2;   // samples: every rotor path is read at least this far back (interpolation needs a newer sample)
// Gear pairs (driving, driven) per semitone from C; the tooth counts set the octave.
constexpr std::array<std::array<int, 2>, 12> gears{{{85, 104}, {71, 82}, {67, 73}, {105, 108}, {103, 100}, {84, 77},
                                                    {74, 64}, {98, 80}, {96, 74}, {88, 64}, {67, 46}, {108, 70}}};

constexpr std::array<ParameterSpec, parameterCount> specs{{
    {"db16", "拉杆 16'", 0, 8, 8, 1}, {"db513", "拉杆 5⅓'", 0, 8, 8, 1}, {"db8", "拉杆 8'", 0, 8, 8, 1},
    {"db4", "拉杆 4'", 0, 8, 0, 1}, {"db223", "拉杆 2⅔'", 0, 8, 0, 1}, {"db2", "拉杆 2'", 0, 8, 0, 1},
    {"db135", "拉杆 1⅗'", 0, 8, 0, 1}, {"db113", "拉杆 1⅓'", 0, 8, 0, 1}, {"db1", "拉杆 1'", 0, 8, 0, 1},
    {"perc", "打击泛音", 0, 1, 0, 1, "", "关|开"},
    {"percHarmonic", "打击泛音音高", 0, 1, 1, 1, "", "二次|三次"},
    {"percDecay", "打击衰减", 100, 3000, 500, 0, "ms"},
    {"percLevel", "打击音量", -24, 6, 0, 0, "dB"},
    {"click", "键击声", 0, 100, 50, 0, "%"},
    {"vibrato", "颤音/合唱", 0, 6, 0, 1, "", "关|V1|V2|V3|C1|C2|C3"},
    {"leakage", "音轮串音", -100, -40, -70, 0, "dB"},
    {"drive", "箱体推动", 0, 24, 0, 0, "dB"},
    {"leslie", "Leslie", 0, 2, 1, 1, "", "关|慢|快"},
    {"hornRamp", "号角加速", .2f, 10, .9f, 0, "s"},
    {"drumRamp", "低音转筒加速", .5f, 15, 5.5f, 0, "s"},
    {"width", "话筒宽度", 0, 180, 120, 0, "°"},
    {"gain", "总音量", -48, 12, -18, 0, "dB"},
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
const std::array<std::array<int, drawbarCount>, keyCount>& wheelTable() {
    static const auto table = [] {
        std::array<std::array<int, drawbarCount>, keyCount> t{};
        for (int k = 0; k < keyCount; ++k)
            for (int d = 0; d < drawbarCount; ++d) t[(size_t)k][(size_t)d] = wheelFor(k, d);
        return t;
    }();
    return table;
}
inline double dbToGain(double db) { return std::pow(10.0, db / 20.0); }
inline double t60Step(double seconds, double rate) { return std::pow(10.0, -3.0 / std::max(1.0, seconds * rate)); }
inline uint64_t mix(uint64_t x) {   // splitmix64
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
inline double unit(uint64_t seed) { return (double)(mix(seed) >> 11) * (1.0 / 9007199254740992.0); }

// Butterworth (Q = 1/sqrt 2) TPT state-variable section; two in series make a Linkwitz-Riley 4th-order filter.
struct Section {
    double g = 0, k = 1.4142135623730951, a1 = 0, a2 = 0, a3 = 0;
    void set(double frequency, double rate) noexcept {
        g = std::tan(pi * frequency / rate);
        a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    double low(double x, double* s) const noexcept {
        const auto v3 = x - s[1], v1 = a1 * s[0] + a2 * v3, v2 = s[1] + a2 * s[0] + a3 * v3;
        s[0] = 2 * v1 - s[0]; s[1] = 2 * v2 - s[1];
        return v2;
    }
    double high(double x, double* s) const noexcept {
        const auto v3 = x - s[1], v1 = a1 * s[0] + a2 * v3, v2 = s[1] + a2 * s[0] + a3 * v3;
        s[0] = 2 * v1 - s[0]; s[1] = 2 * v2 - s[1];
        return x - k * v1 - v2;
    }
};

// Cubic Hermite read from a power-of-two ring (data, mask), `delay` (>= 1) samples behind the newest sample at `at`.
double readRing(const double* data, size_t mask, size_t at, double delay) noexcept {
    const auto whole = (size_t)delay;
    const double t = delay - (double)whole;
    const auto sample = [&](size_t back) { return data[(at + mask + 1 - back) & mask]; };
    const double y0 = sample(whole - 1), y1 = sample(whole), y2 = sample(whole + 1), y3 = sample(whole + 2);
    const double c1 = .5 * (y2 - y0), c2 = y0 - 2.5 * y1 + 2 * y2 - .5 * y3, c3 = .5 * (y3 - y0) + 1.5 * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}
size_t ringSize(double seconds, double rate) {
    size_t size = 16;
    while (size < (size_t)(seconds * rate) + 8) size <<= 1;
    return size;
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
double wheelFrequency(int wheel) {
    wheel = std::clamp(wheel, 1, wheelCount);
    if (wheel <= 84) {
        const int octave = (wheel - 1) / 12, semitone = (wheel - 1) % 12;
        const auto& gear = gears[(size_t)semitone];
        return 20.0 * (2 << octave) * gear[0] / gear[1];
    }
    const auto& gear = gears[(size_t)(5 + wheel - 85)];   // 192-tooth wheels on the F..B gears
    return 20.0 * 192 * gear[0] / gear[1];
}
int wheelFor(int key, int drawbar) {
    int wheel = 13 + std::clamp(key, 0, keyCount - 1) + drawbarSemitones[(size_t)std::clamp(drawbar, 0, drawbarCount - 1)];
    if (wheel < 13) wheel += 12;
    while (wheel > wheelCount) wheel -= 12;
    return wheel;
}
int keyForNote(int note) {
    while (note < lowestNote) note += 12;
    while (note > lowestNote + keyCount - 1) note -= 12;
    return note - lowestNote;
}
double drawbarGain(float setting) {
    const auto n = std::clamp((int)std::lround(setting), 0, 8);
    return n == 0 ? 0.0 : dbToGain(-3.0 * (8 - n));
}

struct OrganEngine::Key {
    bool down = false;
    std::array<double, drawbarCount> contact{}, step{};
    std::array<int, drawbarCount> wait{};
    bool active() const noexcept {
        if (down) return true;
        for (int d = 0; d < drawbarCount; ++d) if (contact[(size_t)d] > 0 || step[(size_t)d] != 0) return true;
        return false;
    }
};

OrganEngine::OrganEngine() : keys(keyCount), wheelRe(wheelCount), wheelIm(wheelCount), amplitude(wheelCount) {}
OrganEngine::~OrganEngine() = default;

void OrganEngine::prepare(double sampleRate) {
    rate = sampleRate > 0 ? sampleRate : 48000;
    scanner.assign(ringSize(scannerBase + scannerSwing.back() + .001, rate), 0.0);
    rotor.assign(2 * ringSize(2 * hornRadius / soundSpeed + .001, rate), 0.0);   // horn half, drum half
    reset();
}
void OrganEngine::reset() noexcept {
    for (auto& k : keys) k = Key{};
    for (int w = 0; w < wheelCount; ++w) {   // wheels run from their own (seeded) phases, like a real generator
        const double phase = twoPi * unit(0x5eedull * 131 + (uint64_t)w);
        wheelRe[(size_t)w] = std::cos(phase); wheelIm[(size_t)w] = std::sin(phase);
    }
    std::fill(scanner.begin(), scanner.end(), 0.0);
    std::fill(rotor.begin(), rotor.end(), 0.0);
    lowState.fill(0); highState.fill(0);
    scannerAt = rotorAt = 0;
    percEnvelope = leakGate = scanPhase = 0;
    hornTheta = drumTheta = 0;
    hornHz = -1;   // snap the rotors to their target speed on the next render
    modulation = 0;
    strikes = 0;
    lastPeak = 0;
}

void OrganEngine::noteOn(int note, float velocity, const Settings& s) noexcept {
    if (note < 0 || note > 127) return;
    if (velocity <= 0) { noteOff(note); return; }
    auto& key = keys[(size_t)keyForNote(note)];
    if (key.down) return;
    const bool first = heldKeys() == 0;
    const double amount = std::clamp((double)s[click], 0.0, 100.0) / 100;
    const double spread = amount * clickSpread * rate, ramp = std::max(1.0, (1 - amount) * clickRamp * rate);
    ++strikes;
    key.down = true;
    for (int d = 0; d < drawbarCount; ++d) {
        key.wait[(size_t)d] = (int)std::lround(unit((uint64_t)keyForNote(note) * 1000003ull + (uint64_t)strikes * 977ull + (uint64_t)d) * spread);
        key.step[(size_t)d] = 1 / ramp;
    }
    if (first) percEnvelope = 1;   // single trigger: only a key pressed with no other key held restarts it
    releaseSpread = spread; releaseRamp = ramp;
}
void OrganEngine::noteOff(int note) noexcept {
    if (note < 0 || note > 127) return;
    auto& key = keys[(size_t)keyForNote(note)];
    if (!key.down) return;
    key.down = false;
    ++strikes;
    for (int d = 0; d < drawbarCount; ++d) {
        key.wait[(size_t)d] = (int)std::lround(unit((uint64_t)keyForNote(note) * 1000003ull + (uint64_t)strikes * 977ull + (uint64_t)d) * releaseSpread);
        key.step[(size_t)d] = -1 / releaseRamp;
    }
}
void OrganEngine::allNotesOff() noexcept {
    for (int n = lowestNote; n < lowestNote + keyCount; ++n) noteOff(n);
}
void OrganEngine::modWheel(int value) noexcept { modulation = value; }
int OrganEngine::heldKeys() const noexcept {
    return (int)std::count_if(keys.begin(), keys.end(), [](const Key& k) { return k.down; });
}
std::vector<int> OrganEngine::keysDown() const {
    std::vector<int> result;
    for (int k = 0; k < keyCount; ++k) if (keys[(size_t)k].down) result.push_back(lowestNote + k);
    return result;
}

void OrganEngine::render(float* left, float* right, int frames, const Settings& s) noexcept {
    if (frames <= 0) return;
    // tone generator: wheel rotations for this block (the motor speed follows "tune")
    const double motor = std::exp2(s[tune] / 1200.0);
    std::array<double, wheelCount> stepRe{}, stepIm{};
    for (int w = 0; w < wheelCount; ++w) {
        const double omega = twoPi * wheelFrequency(w + 1) * motor / rate;
        stepRe[(size_t)w] = std::cos(omega); stepIm[(size_t)w] = std::sin(omega);
    }
    const bool percussion = s[perc] >= .5f;
    std::array<double, drawbarCount> bus{};
    for (int d = 0; d < drawbarCount; ++d) bus[(size_t)d] = busbar * drawbarGain(s[(size_t)(db16 + d)]);
    if (percussion) bus[8] = 0;   // the 1' busbar carries the percussion
    const int percBar = s[percHarmonic] >= .5f ? 4 : 3;
    const double percAmp = busbar * dbToGain(s[percLevel]), percStep = t60Step(s[percDecay] * .001, rate);
    const double leak = s[leakage] <= -99.99f ? 0.0 : busbar * dbToGain(s[leakage]);
    const double leakStep = 1 / (leakRamp * rate);
    const auto& table = wheelTable();
    const double clickAmount = std::clamp((double)s[click], 0.0, 100.0) / 100;
    releaseSpread = clickAmount * clickSpread * rate;
    releaseRamp = std::max(1.0, (1 - clickAmount) * clickRamp * rate);
    // scanner, drive, Leslie
    const int vib = std::clamp((int)std::lround(s[vibrato]), 0, 6);
    const double swing = vib == 0 ? 0 : scannerSwing[(size_t)((vib - 1) % 3)] * rate, base = scannerBase * rate;
    const double k = dbToGain(s[drive]) - 1, driveNorm = k > 1e-6 ? 1 / std::tanh(k) : 1;
    const int mode = std::clamp((int)std::lround(s[leslie]), 0, 2);
    const bool fast = mode == 2 || (mode == 1 && modulation >= 64);
    const double hornTarget = fast ? hornFast : hornSlow, drumTarget = fast ? drumFast : drumSlow;
    if (hornHz < 0) { hornHz = hornTarget; drumHz = drumTarget; }
    const double hornFollow = 1 - std::exp(-std::log(10.0) / (std::max(.01, (double)s[hornRamp]) * rate));
    const double drumFollow = 1 - std::exp(-std::log(10.0) / (std::max(.01, (double)s[drumRamp]) * rate));
    Section split;
    split.set(crossover, rate);
    const double half = std::clamp((double)s[width], 0.0, 180.0) * pi / 360;
    const double output = dbToGain(s[gain]);
    const size_t rotorHalf = rotor.size() / 2, rotorMask = rotorHalf - 1, scannerMask = scanner.size() - 1;
    float blockPeak = 0;

    for (int n = 0; n < frames; ++n) {
        std::fill(amplitude.begin(), amplitude.end(), 0.0);
        bool anyDown = false;
        for (int kk = 0; kk < keyCount; ++kk) {
            auto& key = keys[(size_t)kk];
            if (!key.active()) continue;
            anyDown |= key.down;
            const auto& wheels = table[(size_t)kk];
            for (int d = 0; d < drawbarCount; ++d) {
                auto& c = key.contact[(size_t)d];
                if (key.step[(size_t)d] != 0) {
                    if (key.wait[(size_t)d] > 0) --key.wait[(size_t)d];
                    else {
                        c += key.step[(size_t)d];
                        if (c >= 1) { c = 1; key.step[(size_t)d] = 0; }
                        else if (c <= 0) { c = 0; key.step[(size_t)d] = 0; }
                    }
                }
                if (c <= 0) continue;
                amplitude[(size_t)(wheels[(size_t)d] - 1)] += bus[(size_t)d] * c;
                if (percussion && d == percBar && key.down) amplitude[(size_t)(wheels[(size_t)d] - 1)] += percAmp * percEnvelope * c;
            }
        }
        leakGate = anyDown ? std::min(1.0, leakGate + leakStep) : std::max(0.0, leakGate - leakStep);
        const double leakNow = leak * leakGate;
        double x = 0;
        for (int w = 0; w < wheelCount; ++w) {
            const double re = wheelRe[(size_t)w], im = wheelIm[(size_t)w];
            x += (amplitude[(size_t)w] + leakNow) * im;
            wheelRe[(size_t)w] = re * stepRe[(size_t)w] - im * stepIm[(size_t)w];
            wheelIm[(size_t)w] = re * stepIm[(size_t)w] + im * stepRe[(size_t)w];
        }
        percEnvelope *= percStep;

        // scanner vibrato / chorus: triangle-swept delay
        if (vib > 0) {
            scannerAt = (scannerAt + 1) & scannerMask;
            scanner[scannerAt] = x;
            const double frac = scanPhase - std::floor(scanPhase);
            const double tri = 1 - std::abs(2 * frac - 1);
            const double wet = readRing(scanner.data(), scannerMask, scannerAt, base + swing * tri);
            x = vib <= 3 ? wet : .5 * (x + wet);
        }
        scanPhase += scannerRate / rate;
        if (scanPhase >= 1) scanPhase -= 1;
        if (k > 1e-6) x = std::tanh(k * x) * driveNorm;

        // Leslie
        hornHz += (hornTarget - hornHz) * hornFollow;
        drumHz += (drumTarget - drumHz) * drumFollow;
        double l = x, r = x;
        if (mode > 0) {
            const double low = split.low(split.low(x, &lowState[0]), &lowState[2]);
            const double high = split.high(split.high(x, &highState[0]), &highState[2]);
            rotorAt = (rotorAt + 1) & rotorMask;
            rotor[rotorAt] = high;
            rotor[rotorHalf + rotorAt] = low;
            const auto hear = [&](double theta, double radius, double depth, const double* ring, double alpha) {
                const double facing = 1 - std::cos(theta - alpha);
                const double delay = rotorLead + radius * facing / soundSpeed * rate;
                return readRing(ring, rotorMask, rotorAt, delay) * (1 - depth * facing / 2);
            };
            const double* hornRing = rotor.data();
            const double* drumRing = rotor.data() + rotorHalf;
            l = hear(hornTheta, hornRadius, hornDepth, hornRing, -half) + hear(drumTheta, drumRadius, drumDepth, drumRing, -half);
            r = hear(hornTheta, hornRadius, hornDepth, hornRing, half) + hear(drumTheta, drumRadius, drumDepth, drumRing, half);
        }
        hornTheta += twoPi * hornHz / rate;
        drumTheta += twoPi * drumHz / rate;
        if (hornTheta >= twoPi) hornTheta -= twoPi;
        if (drumTheta >= twoPi) drumTheta -= twoPi;
        left[n] = (float)(l * output);
        right[n] = (float)(r * output);
        blockPeak = std::max({blockPeak, std::abs(left[n]), std::abs(right[n])});
    }
    for (int w = 0; w < wheelCount; ++w) {   // keep the wheel rotors on the unit circle
        const double norm = 1 / std::hypot(wheelRe[(size_t)w], wheelIm[(size_t)w]);
        wheelRe[(size_t)w] *= norm; wheelIm[(size_t)w] *= norm;
    }
    lastPeak = blockPeak;
}
}
