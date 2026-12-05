// Sound-design helpers for afm_synth: level balancing, constrained
// randomisation and sound matching. Everything here works on Settings and
// renders with its own offline SynthEngine, so the host, the MCP tools and the
// offline fixture share one implementation.
#include "SynthDSP.h"
#include "SamplerDSP.h"
#include <cmath>
#include <stdexcept>
#include <thread>

namespace afm::synth {
using namespace juce;
namespace {
struct Rng {
    uint32_t state;
    explicit Rng(uint32_t seed) : state(seed ? seed : 0x2545f491u) {}
    uint32_t next() noexcept { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
    float unit() noexcept { return (next() >> 8) * (1.0f / 16777216.0f); }
    float range(float lo, float hi) noexcept { return lo + (hi - lo) * unit(); }
    float logRange(float lo, float hi) noexcept { return lo * std::pow(hi / lo, unit()); }
    bool chance(float p) noexcept { return unit() < p; }
    template <typename T> T pick(std::initializer_list<T> values) noexcept {
        return *(values.begin() + std::min((int)values.size() - 1, (int)(unit() * (float)values.size())));
    }
    float gauss() noexcept {  // Box-Muller
        const auto u = std::max(1.0e-7f, unit()), v = unit();
        return std::sqrt(-2 * std::log(u)) * std::cos(MathConstants<float>::twoPi * v);
    }
};

int paramAt(const char* id) {
    const auto i = parameterIndex(id);
    jassert(i >= 0);
    return i;
}
float clampTo(int i, float value) {
    const auto& spec = parameterSpecs()[(size_t)i];
    return jlimit(spec.minimum, spec.maximum, spec.step >= 1 ? std::round(value) : value);
}

/** Mono render of one note (or chord) on a reusable engine. */
std::vector<float> renderNotes(SynthEngine& engine, const Settings& s, std::initializer_list<int> notes, float velocity,
                               double rate, int frames, int holdFrames) {
    engine.reset();
    std::vector<float> mono((size_t)frames);
    std::vector<float> l(256), r(256);
    SynthContext context;
    for (auto n : notes) engine.noteOn(n, velocity, s);
    bool released = false;
    for (int at = 0; at < frames;) {
        if (!released && at >= holdFrames) { for (auto n : notes) engine.noteOff(n, s); released = true; }
        auto count = std::min(256, frames - at);
        if (!released) count = std::min(count, holdFrames - at);
        engine.render(l.data(), r.data(), count, s, context);
        for (int i = 0; i < count; ++i) mono[(size_t)(at + i)] = .5f * (l[(size_t)i] + r[(size_t)i]);
        at += count;
    }
    return mono;
}
}

float renderPeak(const Settings& s, const UserTables* tables) {
    SynthEngine engine;
    engine.prepare(48000, 256);
    if (tables) for (int o = 0; o < oscillators; ++o) engine.setUserTable(o, (*tables)[(size_t)o]);
    std::vector<float> l(256), r(256);
    SynthContext context;
    for (const auto note : {60, 64, 67}) engine.noteOn(note, .8f, s);
    float peak = 0;
    for (int at = 0; at < 48000 * 5 / 2; at += 256) {
        if (at == 48000 * 3 / 2 - 64) for (const auto note : {60, 64, 67}) engine.noteOff(note, s);
        engine.render(l.data(), r.data(), 256, s, context);
        for (int i = 0; i < 256; ++i) peak = std::max(peak, std::max(std::abs(l[(size_t)i]), std::abs(r[(size_t)i])));
    }
    return peak;
}

void balanceLevel(Settings& s, float targetDb, const UserTables* tables) {
    for (int pass = 0; pass < 2; ++pass) {  // the FX (drive, compressor) make level slightly non-linear in master
        const auto peak = renderPeak(s, tables);
        if (peak < 1.0e-6f) return;
        const auto adjust = targetDb - 20 * std::log10(peak);
        s[master] = clampTo(master, s[master] + adjust);
        if (std::abs(adjust) < .5f) return;
    }
}

// ---------------- randomisation ----------------
Settings randomize(const Settings& current, const RandomOptions& options, const UserTables* tables) {
    Rng rng(options.seed);
    const auto amount = jlimit(0.0f, 1.0f, options.amount);
    const auto& specs = parameterSpecs();
    Settings s = current;
    const auto has = [&](RandomGroup g) { return (options.groups & g) != 0; };
    // Move a continuous parameter towards `value` by `amount`; switch a choice/toggle with probability `amount`.
    const auto move = [&](const char* id, float value) {
        const auto i = paramAt(id);
        const auto& spec = specs[(size_t)i];
        const bool discrete = spec.step >= 1;
        if (discrete) { if (amount >= 1 || rng.chance(amount)) s[(size_t)i] = clampTo(i, value); }
        else s[(size_t)i] = clampTo(i, s[(size_t)i] + amount * (value - s[(size_t)i]));
    };
    const auto style = options.style == RandomStyle::any
        ? rng.pick({RandomStyle::bass, RandomStyle::lead, RandomStyle::pad, RandomStyle::pluck, RandomStyle::keys}) : options.style;
    struct Envelope { float a0, a1, d0, d1, s0, s1, r0, r1; };
    struct Shape { Envelope amp, mod; float cut0, cut1, envAmount0, envAmount1; int unison0, unison1; };
    const Shape shape = [&]() -> Shape {
        switch (style) {
            case RandomStyle::bass: return {{.5f, 6, 200, 1500, .5f, 1, 30, 200}, {.5f, 3, 80, 600, 0, .3f, 50, 300}, 150, 1400, 12, 48, 1, 3};
            case RandomStyle::lead: return {{1, 30, 300, 2000, .7f, 1, 80, 400}, {1, 20, 150, 1200, .1f, .5f, 100, 400}, 800, 7000, 0, 36, 1, 5};
            case RandomStyle::pad: return {{250, 2500, 800, 4000, .6f, 1, 900, 5000}, {300, 3000, 1000, 6000, .2f, .8f, 800, 4000}, 500, 5000, 0, 24, 3, 9};
            case RandomStyle::pluck: return {{.5f, 4, 150, 900, 0, .1f, 80, 500}, {.5f, 3, 80, 500, 0, .1f, 60, 300}, 300, 2500, 24, 60, 1, 3};
            case RandomStyle::keys: return {{.5f, 5, 500, 3000, .15f, .6f, 120, 600}, {.5f, 5, 300, 2000, 0, .4f, 100, 500}, 1500, 9000, 0, 24, 1, 2};
            default: return {{.5f, 3000, 20, 8000, 0, 1, 10, 6000}, {.5f, 3000, 20, 8000, 0, 1, 10, 4000}, 80, 16000, -48, 72, 1, 9};
        }
    }();
    if (has(groupVoice)) {
        if (style == RandomStyle::bass || style == RandomStyle::lead) {
            move("voiceMode", rng.chance(.5f) ? 2.0f : rng.chance(.5f) ? 1.0f : 0.0f);
            move("glide", rng.chance(.6f) ? rng.range(10, 120) : 0.0f);
        } else { move("voiceMode", 0); move("glide", 0); }
    }
    if (has(groupOsc)) {
        const char* letters[]{"a", "b", "c"};
        const auto octave = style == RandomStyle::bass ? -1.0f : style == RandomStyle::pad && rng.chance(.3f) ? -1.0f : 0.0f;
        for (int o = 0; o < oscillators; ++o) {
            const auto id = [&](const char* name) { static thread_local std::string text; text = std::string(letters[o]) + "." + name; return text.c_str(); };
            const bool on = o == 0 || rng.chance(o == 1 ? .6f : .25f);
            move(id("on"), on ? 1.0f : 0.0f);
            move(id("table"), (float)(int)rng.range(0, (float)tableCount - .01f));
            move(id("position"), rng.unit());
            const auto warp = rng.chance(.5f) ? 0.0f : (float)rng.pick({1, 2, 3, 4, 5, 7});
            move(id("warp"), warp);
            move(id("warpAmount"), warp == 0 ? 0.0f : rng.range(.1f, .7f));
            move(id("octave"), o == 0 ? octave : octave + rng.pick({0.0f, 0.0f, 1.0f, -1.0f}));
            move(id("semi"), o == 0 ? 0.0f : rng.pick({0.0f, 0.0f, 7.0f, -5.0f, 12.0f}));
            move(id("fine"), o == 0 ? 0.0f : rng.range(-12, 12));
            move(id("unison"), std::round(rng.range((float)shape.unison0, (float)shape.unison1 + .99f)));
            move(id("detune"), rng.range(.05f, .4f));
            move(id("level"), rng.range(.5f, .85f));
            move(id("pan"), o == 0 ? 0.0f : rng.range(-.3f, .3f));
            move(id("route"), 0);
        }
        move("sub.on", rng.chance(style == RandomStyle::bass ? .7f : .25f) ? 1.0f : 0.0f);
        move("sub.shape", (float)rng.pick({0, 0, 1, 3}));
        move("sub.level", rng.range(.3f, .7f));
        move("noise.on", rng.chance(.25f) ? 1.0f : 0.0f);
        move("noise.level", rng.range(.05f, .25f));
        move("noise.color", rng.range(-.6f, .6f));
    }
    if (has(groupFilter)) {
        constexpr float lp12 = 0, lp24 = 1, bandpass = 4, ladder = 7, combPlus = 8, formant = 10;
        const auto type = rng.chance(.85f) ? rng.pick({lp24, lp24, lp12, ladder, ladder}) : rng.pick({bandpass, combPlus, formant});
        move("f1.on", 1);
        move("f1.type", type);
        move("f1.cutoff", rng.logRange(shape.cut0, shape.cut1));
        move("f1.resonance", rng.range(0, type == combPlus ? .9f : .6f));
        move("f1.drive", rng.chance(.4f) ? rng.range(0, 12) : 0.0f);
        move("f1.keytrack", rng.range(.2f, .8f));
        move("f1.envAmount", rng.range(shape.envAmount0, shape.envAmount1));
        move("f1.mix", 1);
        move("f2.on", rng.chance(.2f) ? 1.0f : 0.0f);
        move("f2.type", 2);  // high-pass 12: thins the low end when on
        move("f2.cutoff", rng.logRange(30, 300));
    }
    if (has(groupEnv)) {
        const auto envelope = [&](const char* prefix, const Envelope& e) {
            const auto id = [&](const char* name) { static thread_local std::string text; text = std::string(prefix) + "." + name; return text.c_str(); };
            move(id("attack"), rng.logRange(e.a0, e.a1));
            move(id("hold"), 0);
            move(id("decay"), rng.logRange(e.d0, e.d1));
            move(id("sustain"), rng.range(e.s0, e.s1));
            move(id("release"), rng.logRange(e.r0, e.r1));
            move(id("curve"), rng.range(.3f, .7f));
        };
        envelope("env1", shape.amp);
        envelope("env2", shape.mod);
        envelope("env3", {1, 1500, 100, 4000, 0, 1, 50, 2000});
    }
    if (has(groupLfo)) for (int l = 0; l < lfos; ++l) {
        const auto prefix = "lfo" + std::to_string(l + 1) + ".";
        move((prefix + "shape").c_str(), (float)rng.pick({0, 0, 1, 2, 3, 6}));
        move((prefix + "sync").c_str(), rng.chance(.4f) ? 1.0f : 0.0f);
        move((prefix + "rate").c_str(), rng.logRange(.1f, 7));
        move((prefix + "division").c_str(), (float)rng.pick({3, 4, 6, 9, 11}));
        move((prefix + "mode").c_str(), rng.chance(.7f) ? 1.0f : 0.0f);
    }
    if (has(groupMatrix)) {
        if (amount >= .6f) {
            for (int i = 0; i < slots; ++i) {
                s[(size_t)slot(i, slotSource)] = 0; s[(size_t)slot(i, slotVia)] = 0;
                s[(size_t)slot(i, slotTarget)] = 0; s[(size_t)slot(i, slotAmount)] = 0;
            }
            struct Idea { int source, target; float lo, hi; int via = srcNone; };
            const Idea ideas[]{{srcLfo1, tgtAPosition, .15f, .45f}, {srcLfo2, tgtF1Cutoff, .04f, .15f}, {srcEnv3, tgtAWarp, .2f, .6f},
                {srcVelocity, tgtAmp, .15f, .4f}, {srcModWheel, tgtF1Cutoff, .2f, .5f}, {srcLfo3, tgtPitch, .002f, .006f, srcModWheel},
                {srcRandom, tgtF1Cutoff, .04f, .12f}, {srcAftertouch, tgtF1Cutoff, .1f, .3f}, {srcLfo4, tgtPan, .1f, .35f},
                {srcEnv3, tgtBPosition, .2f, .6f}};
            // Macros 1/2 always drive brightness and timbre so an agent has two big, safe knobs.
            int next = 0;
            const auto add = [&](int source, int target, float value, int via = srcNone) {
                if (next >= slots) return;
                s[(size_t)slot(next, slotSource)] = (float)source; s[(size_t)slot(next, slotVia)] = (float)via;
                s[(size_t)slot(next, slotTarget)] = (float)target; s[(size_t)slot(next, slotAmount)] = value;
                ++next;
            };
            add(srcMacro1, tgtF1Cutoff, .5f);
            add(srcMacro2, tgtAPosition, .5f);
            const auto count = (int)rng.range(1, 4.99f);
            for (int k = 0; k < count; ++k) {
                const auto& idea = ideas[(size_t)std::min(9, (int)(rng.unit() * 10))];
                add(idea.source, idea.target, rng.range(idea.lo, idea.hi), idea.via);
            }
        } else {
            for (int i = 0; i < slots; ++i) {
                auto& value = s[(size_t)slot(i, slotAmount)];
                if (value != 0) value = jlimit(-1.0f, 1.0f, value * (1 + amount * rng.range(-.5f, .5f)));
            }
        }
    }
    if (has(groupFx)) {
        const bool pad = style == RandomStyle::pad;
        move("dist.on", rng.chance(style == RandomStyle::bass ? .4f : .15f) ? 1.0f : 0.0f);
        move("dist.type", (float)rng.pick({0, 0, 3, 2}));
        move("dist.drive", rng.range(4, 18));
        move("dist.mix", rng.range(.3f, 1));
        move("comp.on", rng.chance(style == RandomStyle::bass ? .5f : .2f) ? 1.0f : 0.0f);
        move("comp.depth", rng.range(.3f, .8f));
        move("chorus.on", rng.chance(pad ? .7f : .3f) ? 1.0f : 0.0f);
        move("chorus.mix", rng.range(.2f, .5f));
        move("phaser.on", rng.chance(.12f) ? 1.0f : 0.0f);
        move("delay.on", rng.chance(style == RandomStyle::lead || style == RandomStyle::pluck ? .5f : .2f) ? 1.0f : 0.0f);
        move("delay.mix", rng.range(.12f, .3f));
        move("delay.feedback", rng.range(.2f, .5f));
        move("reverb.on", rng.chance(pad ? .9f : .45f) ? 1.0f : 0.0f);
        move("reverb.mix", rng.range(.12f, pad ? .45f : .3f));
        move("reverb.decay", rng.logRange(1, pad ? 8 : 3.5f));
    }
    s[(size_t)paramAt("a.on")] = 1;  // never silent
    balanceLevel(s, -6, tables);
    return s;
}

// ---------------- sound matching ----------------
namespace {
constexpr int bandCount = 32;
constexpr double frameSeconds = .085, hopSeconds = .0425, lowBand = 80, highBand = 14000;
struct Features {
    std::vector<std::array<float, bandCount>> shape;  // dB per band relative to the frame's total energy
    std::vector<float> loudness;                       // frame energy in dB relative to the loudest frame
};

Features analyse(const float* x, int frames, double rate, int frameCount) {
    const auto window = (int)std::round(frameSeconds * rate), hop = (int)std::round(hopSeconds * rate);
    int order = 1;
    while ((1 << order) < window) ++order;
    const auto size = 1 << order;
    dsp::FFT fft(order);
    std::vector<float> buffer((size_t)size * 2), hann((size_t)window);
    for (int i = 0; i < window; ++i) hann[(size_t)i] = .5f - .5f * std::cos(MathConstants<float>::twoPi * (float)i / (float)(window - 1));
    // Triangular bands on a log-frequency axis.
    std::array<double, bandCount + 2> edges{};
    for (int b = 0; b < bandCount + 2; ++b) edges[(size_t)b] = lowBand * std::pow(highBand / lowBand, (double)b / (bandCount + 1));
    Features f;
    f.shape.resize((size_t)frameCount);
    f.loudness.resize((size_t)frameCount);
    float loudest = -200;
    for (int k = 0; k < frameCount; ++k) {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        const auto start = k * hop;
        for (int i = 0; i < window; ++i) {
            const auto at = start + i;
            buffer[(size_t)i] = at < frames ? x[at] * hann[(size_t)i] : 0.0f;
        }
        fft.performFrequencyOnlyForwardTransform(buffer.data(), true);
        std::array<double, bandCount> energy{};
        double total = 1.0e-12;
        for (int bin = 1; bin < size / 2; ++bin) {
            const auto hz = bin * rate / size;
            if (hz < edges[0] || hz >= edges[bandCount + 1]) continue;
            const auto power = (double)buffer[(size_t)bin] * buffer[(size_t)bin];
            total += power;
            for (int b = 0; b < bandCount; ++b) {
                const auto lo = edges[(size_t)b], mid = edges[(size_t)b + 1], hi = edges[(size_t)b + 2];
                if (hz <= lo || hz >= hi) continue;
                energy[(size_t)b] += power * (hz < mid ? (hz - lo) / (mid - lo) : (hi - hz) / (hi - mid));
            }
        }
        for (int b = 0; b < bandCount; ++b)
            f.shape[(size_t)k][(size_t)b] = std::max(-60.0f, (float)(10 * std::log10(energy[(size_t)b] / total + 1.0e-12)));
        f.loudness[(size_t)k] = (float)(10 * std::log10(total / size));
        loudest = std::max(loudest, f.loudness[(size_t)k]);
    }
    for (auto& value : f.loudness) value = std::max(-90.0f, value - loudest);
    return f;
}

float compare(const Features& target, const Features& candidate) {
    double spectral = 0, weights = 0, contour = 0;
    int contourFrames = 0;
    for (size_t k = 0; k < target.loudness.size(); ++k) {
        const auto t = target.loudness[k], c = k < candidate.loudness.size() ? candidate.loudness[k] : -90.0f;
        if (t > -60 || c > -60) { contour += std::min(60.0f, std::abs(t - c)); ++contourFrames; }
        const auto w = jlimit(0.0f, 1.0f, (t + 50) / 50);
        if (w <= 0) continue;
        double d = 30;  // candidate silent while the target sounds
        if (c > -70) {
            d = 0;
            for (int b = 0; b < bandCount; ++b) d += std::abs(target.shape[k][(size_t)b] - candidate.shape[k][(size_t)b]);
            d /= bandCount;
        }
        spectral += w * d; weights += w;
    }
    return (float)((weights > 0 ? spectral / weights : 30) + (contourFrames ? contour / contourFrames : 0));
}

struct Gene { int param; float lo, hi; bool log; std::vector<float> values; };  // values: discrete choices
std::vector<Gene> genes() {
    const auto g = [](const char* id, float lo, float hi, bool log = false) { return Gene{paramAt(id), lo, hi, log, {}}; };
    const auto d = [](const char* id, std::vector<float> values) { return Gene{paramAt(id), 0, 0, false, std::move(values)}; };
    return {
        d("a.table", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}), g("a.position", 0, 1), d("a.warp", {0, 0, 1, 2, 3, 4, 5, 7}),
        g("a.warpAmount", 0, 1), d("a.unison", {1, 1, 1, 3, 5, 7}), g("a.detune", 0, .6f),
        d("b.on", {0, 1}), d("b.table", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}), g("b.position", 0, 1), d("b.octave", {-1, 0, 0, 1, 2}),
        d("b.semi", {0, 0, 7, -5}), g("b.level", 0, 1), g("b.fine", -15, 15),
        d("sub.on", {0, 1}), g("sub.level", 0, 1), d("noise.on", {0, 1}), g("noise.level", 0, .6f), g("noise.color", -1, 1),
        d("f1.type", {0, 1, 7, 2, 4}), g("f1.cutoff", 40, 20000, true), g("f1.resonance", 0, .85f), g("f1.drive", 0, 18),
        g("f1.envAmount", -24, 72), g("f1.keytrack", 0, 1),
        g("env1.attack", .5f, 2000, true), g("env1.decay", 5, 8000, true), g("env1.sustain", 0, 1), g("env1.release", 5, 5000, true),
        g("env2.attack", .5f, 1000, true), g("env2.decay", 5, 5000, true), g("env2.sustain", 0, 1),
        // Structure a factory seed may bring along: the search can switch it off.
        d("c.on", {0, 1}), d("chorus.on", {0, 1}), d("delay.on", {0, 1}), d("reverb.on", {0, 1}), g("reverb.mix", 0, .6f),
        d("dist.on", {0, 1}), d("phaser.on", {0, 1}),
    };
}
// Gene position (0..1) <-> parameter value.
float decode(const Gene& gene, float x) {
    x = jlimit(0.0f, 1.0f, x);
    if (!gene.values.empty()) return gene.values[(size_t)std::min((int)gene.values.size() - 1, (int)(x * (float)gene.values.size()))];
    return gene.log ? gene.lo * std::pow(gene.hi / gene.lo, x) : gene.lo + x * (gene.hi - gene.lo);
}
float encode(const Gene& gene, float value) {
    if (!gene.values.empty()) {
        size_t best = 0;
        for (size_t i = 0; i < gene.values.size(); ++i) if (std::abs(gene.values[i] - value) < std::abs(gene.values[best] - value)) best = i;
        return ((float)best + .5f) / (float)gene.values.size();
    }
    if (gene.log) return jlimit(0.0f, 1.0f, (float)(std::log(std::max(gene.lo, value) / gene.lo) / std::log(gene.hi / gene.lo)));
    return jlimit(0.0f, 1.0f, (value - gene.lo) / (gene.hi - gene.lo));
}

struct Target {
    Features features;
    int frames = 0, hold = 0, frameCount = 0, note = 60;
    double cents = 0, renderRate = 32000;
};
struct Evaluator {
    SynthEngine engine;
    const Target& target;
    explicit Evaluator(const Target& t) : target(t) { engine.prepare(t.renderRate, 256); }
    float operator()(Settings s, int hold) {
        // Tune every oscillator by the residual cents of the detected pitch.
        for (int o = 0; o < oscillators; ++o) s[(size_t)osc(o, oscFine)] = clampTo(osc(o, oscFine), s[(size_t)osc(o, oscFine)] + (float)target.cents);
        s[quality] = 0;
        const auto audio = renderNotes(engine, s, {target.note}, .8f, target.renderRate, target.frames, jlimit(1, target.frames, hold));
        float peak = 0;
        for (auto v : audio) peak = std::max(peak, std::abs(v));
        if (peak < 1.0e-5f || !std::isfinite(peak)) return 1000;
        return compare(target.features, analyse(audio.data(), (int)audio.size(), target.renderRate, target.frameCount));
    }
};

Target prepareTarget(const float* mono, int frames, double rate, const MatchOptions& options) {
    if (frames < (int)(rate * .2)) throw std::invalid_argument("Use at least 0.2 seconds of audio");
    float peak = 0;
    for (int i = 0; i < frames; ++i) peak = std::max(peak, std::abs(mono[i]));
    if (peak < 1.0e-4f) throw std::invalid_argument("The audio is silent");
    int onset = 0;
    while (onset < frames && std::abs(mono[onset]) < peak * .03f) ++onset;
    const auto available = frames - onset;
    const auto length = std::min(available, (int)(rate * jlimit(.3, 6.0, options.maxSeconds)));
    Target t;
    t.frameCount = std::max(2, (int)((length / rate - frameSeconds) / hopSeconds) + 1);
    t.features = analyse(mono + onset, length, rate, t.frameCount);
    // Pitch: detected (or given) note plus the residual in cents.
    AudioBuffer<float> buffer(1, length);
    buffer.copyFrom(0, 0, mono + onset, length);
    const auto root = builtin::detectSampleRoot(buffer, rate);
    t.note = options.note >= 0 ? jlimit(0, 127, options.note) : root.note;
    if (options.note < 0 && root.frequency > 0)
        t.cents = jlimit(-50.0, 50.0, 1200 * std::log2(root.frequency / (440 * std::exp2((root.note - 69) / 12.0))));
    // The candidate holds the key for the part of the sound that is still loud, then releases.
    int lastLoud = 0;
    for (int k = 0; k < t.frameCount; ++k) if (t.features.loudness[(size_t)k] > -24) lastLoud = k;
    t.frames = (int)std::ceil(length / rate * t.renderRate);
    t.hold = jlimit(1, t.frames, (int)(((lastLoud + 1) * hopSeconds + frameSeconds * .5) * t.renderRate));
    return t;
}
}

float matchDistance(const float* mono, int frames, double rate, const Settings& s, int note, double holdSeconds) {
    MatchOptions options;
    options.note = note;
    const auto target = prepareTarget(mono, frames, rate, options);
    Evaluator evaluate(target);
    return evaluate(s, holdSeconds > 0 ? (int)(holdSeconds * target.renderRate) : target.hold);
}

MatchResult matchSound(const float* mono, int frames, double rate, const MatchOptions& options, MatchProgress* progress) {
    const auto target = prepareTarget(mono, frames, rate, options);
    const auto threads = jlimit(1, 8, options.threads > 0 ? options.threads : (int)std::thread::hardware_concurrency() - 1);
    std::vector<std::unique_ptr<Evaluator>> workers;
    for (int i = 0; i < threads; ++i) workers.push_back(std::make_unique<Evaluator>(target));
    const auto budget = std::max(8, options.evaluations);
    int used = 0;
    const auto cancelled = [&] { return progress && progress->cancel.load(std::memory_order_relaxed); };
    const auto report = [&](float best) {
        if (!progress) return;
        progress->progress.store(std::min(1.0f, (float)used / (float)budget), std::memory_order_relaxed);
        progress->distance.store(best, std::memory_order_relaxed);
    };
    // Evaluates a batch in parallel, one engine per worker.
    struct Candidate { Settings settings; int hold; };
    const auto evaluateAll = [&](const std::vector<Candidate>& batch) {
        std::vector<float> scores(batch.size(), 1000);
        std::vector<std::thread> pool;
        std::atomic<size_t> nextItem{0};
        for (int w = 0; w < threads; ++w) pool.emplace_back([&, w] {
            for (size_t i; (i = nextItem.fetch_add(1)) < batch.size();) if (!cancelled()) scores[i] = (*workers[(size_t)w])(batch[i].settings, batch[i].hold);
        });
        for (auto& thread : pool) thread.join();
        used += (int)batch.size();
        return scores;
    };
    // 1. Seeds: the init patch and every factory sound, with their FX kept.
    std::vector<Settings> seeds{defaultSettings()};
    std::vector<std::string> names{"初始化"};
    for (const auto& sound : factorySounds()) { seeds.push_back(sound.values); names.push_back(sound.name); }
    std::vector<Candidate> seedBatch;
    for (auto& seed : seeds) { seed[voiceMode] = 0; seed[glide] = 0; seed[transpose] = 0; seedBatch.push_back({seed, target.hold}); }
    const auto seedScores = evaluateAll(seedBatch);
    const auto bestSeed = (size_t)(std::min_element(seedScores.begin(), seedScores.end()) - seedScores.begin());
    MatchResult result;
    result.seed = names[bestSeed];
    result.startDistance = seedScores[bestSeed];
    report(seedScores[bestSeed]);
    // 2. (1 + lambda) evolution strategies over the genes, elitist, with a 1/5th-style step size rule. Several runs
    //    start from the closest factory sounds and the init patch (the search space has many local optima, e.g.
    //    one per table); after 55 % of the budget only the best run continues.
    const auto list = genes();
    const auto holdGene = list.size();  // extra gene: key-held time (0..1 of the analysed length)
    const auto holdOf = [&](const std::vector<float>& g) { return std::max((int)(.03 * target.renderRate), (int)(g[holdGene] * (float)target.frames)); };
    struct Run { Settings base; std::vector<float> genes; float score; int hold; float sigma; std::string name; };
    std::vector<size_t> order(seeds.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return seedScores[x] < seedScores[y]; });
    std::vector<Run> runs;
    for (size_t k = 0; k < order.size() && runs.size() < 3; ++k) runs.push_back({seeds[order[k]], {}, seedScores[order[k]], target.hold, .22f, names[order[k]]});
    if (std::none_of(runs.begin(), runs.end(), [&](const Run& r) { return r.name == names[0]; }))
        runs.push_back({seeds[0], {}, seedScores[0], target.hold, .3f, names[0]});
    for (auto& run : runs) {
        run.genes.resize(list.size() + 1);
        for (size_t g = 0; g < list.size(); ++g) run.genes[g] = encode(list[g], run.base[(size_t)list[g].param]);
        run.genes[holdGene] = (float)target.hold / (float)target.frames;
    }
    Rng rng(options.seed);
    const auto lambda = std::max(threads, 8);
    const auto generation = [&](Run& run) {
        std::vector<std::vector<float>> children;
        std::vector<Candidate> batch;
        for (int c = 0; c < lambda; ++c) {
            auto child = run.genes;
            // Mutate a random subset (at least one gene) so most steps stay local.
            const auto mutation = std::min(1.0f, 4.0f / (float)child.size() + run.sigma);
            bool changed = false;
            for (size_t g = 0; g < child.size(); ++g) {
                if (!rng.chance(mutation)) continue;
                changed = true;
                const bool continuous = g == holdGene || list[g].values.empty();
                child[g] = continuous ? jlimit(0.0f, 1.0f, child[g] + run.sigma * rng.gauss()) : rng.unit();
            }
            if (!changed) { const auto g = std::min(list.size() - 1, (size_t)(rng.unit() * (float)list.size())); child[g] = rng.unit(); }
            Settings candidate = run.base;
            for (size_t g = 0; g < list.size(); ++g) candidate[(size_t)list[g].param] = clampTo(list[g].param, decode(list[g], child[g]));
            batch.push_back({candidate, holdOf(child)});
            children.push_back(std::move(child));
        }
        const auto scores = evaluateAll(batch);
        const auto winner = (size_t)(std::min_element(scores.begin(), scores.end()) - scores.begin());
        if (scores[winner] < run.score) {
            run.score = scores[winner];
            run.genes = children[winner];
            run.base = batch[winner].settings;
            run.hold = batch[winner].hold;
            run.sigma = std::min(.4f, run.sigma * 1.15f);
        } else run.sigma = std::max(.03f, run.sigma * .85f);
    };
    const auto leader = [&]() -> Run& { return *std::min_element(runs.begin(), runs.end(), [](const Run& x, const Run& y) { return x.score < y.score; }); };
    // Successive halving: equal rounds for every run, the worse half dropped after each, until one remains.
    const auto searchBudget = used + (int)((budget - used) * .7);
    const auto rounds = std::max(1, (int)std::ceil(std::log2((double)runs.size())) + 1);
    for (int round = 0; round < rounds && !cancelled(); ++round) {
        const auto share = (searchBudget - used) / std::max(1, (rounds - round)) / (int)runs.size();
        for (auto& run : runs) for (int spent = 0; spent + lambda <= share && !cancelled(); spent += lambda) {
            generation(run);
            report(leader().score);
        }
        std::sort(runs.begin(), runs.end(), [](const Run& x, const Run& y) { return x.score < y.score; });
        if (runs.size() > 1) runs.resize((runs.size() + 1) / 2);
    }
    Run best = leader();
    while (used + lambda <= searchBudget && !cancelled()) {
        generation(best);
        report(best.score);
    }
    // Polish: coordinate search on the winner. Every gene gets its neighbours (continuous: +/- step; discrete:
    // every other value) in one parallel batch; the improving moves are combined greedily.
    for (float step = .08f; step > .005f && used < budget && !cancelled();) {
        struct Move { size_t gene; float value; };
        std::vector<Move> moves;
        for (size_t g = 0; g < best.genes.size(); ++g) {
            if (g == holdGene || list[g].values.empty()) {
                for (const auto sign : {-1.0f, 1.0f}) {
                    const auto value = jlimit(0.0f, 1.0f, best.genes[g] + sign * step);
                    if (value != best.genes[g]) moves.push_back({g, value});
                }
            } else {
                const auto count = list[g].values.size();
                const auto current = std::min(count - 1, (size_t)(best.genes[g] * (float)count));
                for (size_t v = 0; v < count; ++v)
                    if (v != current && list[g].values[v] != list[g].values[current]) moves.push_back({g, ((float)v + .5f) / (float)count});
            }
        }
        if (used + (int)moves.size() > budget) moves.resize((size_t)std::max(0, budget - used));
        if (moves.empty()) break;
        const auto build = [&](const std::vector<float>& g) {
            Settings candidate = best.base;
            for (size_t k = 0; k < list.size(); ++k) candidate[(size_t)list[k].param] = clampTo(list[k].param, decode(list[k], g[k]));
            return Candidate{candidate, holdOf(g)};
        };
        std::vector<Candidate> batch;
        for (const auto& move : moves) { auto g = best.genes; g[move.gene] = move.value; batch.push_back(build(g)); }
        const auto scores = evaluateAll(batch);
        std::vector<size_t> better;
        for (size_t i = 0; i < moves.size(); ++i) if (scores[i] < best.score) better.push_back(i);
        std::sort(better.begin(), better.end(), [&](size_t x, size_t y) { return scores[x] < scores[y]; });
        if (better.empty()) { step *= .4f; continue; }
        // Best single move first, then try adding the others one gene at a time (each kept only if it helps).
        auto genes = best.genes;
        genes[moves[better[0]].gene] = moves[better[0]].value;
        auto score = scores[better[0]];
        std::vector<bool> taken(best.genes.size());
        taken[moves[better[0]].gene] = true;
        for (size_t k = 1; k < better.size() && used < budget && !cancelled(); ++k) {
            const auto& move = moves[better[k]];
            if (taken[move.gene]) continue;
            auto trial = genes;
            trial[move.gene] = move.value;
            const auto trialScore = evaluateAll({build(trial)})[0];
            if (trialScore < score) { genes = trial; score = trialScore; taken[move.gene] = true; }
        }
        const auto chosen = build(genes);
        best.genes = genes; best.base = chosen.settings; best.hold = chosen.hold; best.score = score;
        report(best.score);
    }
    Settings base = best.base;
    const auto bestHold = best.hold;
    // The result keeps the residual tuning in the oscillators and a balanced level.
    for (int o = 0; o < oscillators; ++o) base[(size_t)osc(o, oscFine)] = clampTo(osc(o, oscFine), base[(size_t)osc(o, oscFine)] + (float)target.cents);
    base[transpose] = 0;
    balanceLevel(base, -6);
    result.settings = base;
    result.distance = best.score;
    result.seed = best.name;
    result.note = target.note;
    result.cents = target.cents;
    result.frequency = 440 * std::exp2((target.note + target.cents / 100 - 69) / 12.0);
    result.evaluations = used;
    result.holdSeconds = bestHold / target.renderRate;
    if (progress) progress->progress.store(1, std::memory_order_relaxed);
    return result;
}
}
