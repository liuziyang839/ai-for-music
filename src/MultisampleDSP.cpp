// Engine for afm_multisample (see MultisampleDSP.h): parameter table, disk streaming and voices.
//
// Amplitude envelope (documented response, used by the acceptance tests):
//   delay: silence; attack: linear 0 -> 1 (from ampeg_start); hold: 1;
//   decay: linear in dB at 100 dB per decay time, until the sustain level;
//   release: linear in dB at 100 dB per release time, from the current level.
//   The voice ends at -100 dB. Release times below 1 ms use 1 ms (no clicks).
// This is exactly the SoundFont 2 definition and a common reading of SFZ.
#include "MultisampleDSP.h"
#include <cmath>
#include <thread>

namespace afm::multisample {
using namespace juce;
namespace {
constexpr ParameterSpec specs[]{
    {"gain", "音量", -48, 12, -3, 0, "dB"},
    {"polyphony", "复音数", 1, 256, 64, 1},
    {"transpose", "移调", -24, 24, 0, 1, "st"},
    {"tune", "微调", -100, 100, 0, 0, "ct"},
    {"bendRange", "弯音范围", 0, 24, 2, 1, "st"},
    {"velocity", "力度灵敏度", 0, 2, 1, 0, "×"},
    {"pan", "声像", -1, 1, 0},
    {"width", "立体声宽度", 0, 2, 1, 0, "×"},
    {"ampMode", "音量包络", 0, 1, 0, 1, "", "文件|自定义"},
    {"attack", "启动", 0, 10000, 2, 0, "ms"},
    {"hold", "保持", 0, 10000, 0, 0, "ms"},
    {"decay", "衰减", 0, 30000, 1000, 0, "ms"},
    {"sustain", "持续", 0, 100, 100, 0, "%"},
    {"release", "释放", 0, 30000, 300, 0, "ms"},
    {"attackScale", "启动倍率", .1f, 10, 1, 0, "×"},
    {"decayScale", "衰减倍率", .1f, 10, 1, 0, "×"},
    {"releaseScale", "释放倍率", .1f, 10, 1, 0, "×"},
    {"filter", "滤波器", 0, 7, 0, 1, "", "文件|关闭|低通12|低通24|高通12|高通24|带通|陷波"},
    {"cutoff", "截止频率", 20, 20000, 8000, 0, "Hz"},
    {"resonance", "谐振", 0, 24, 0, 0, "dB"},
    {"keytrack", "键盘跟踪", 0, 100, 0, 0, "%"},
    {"brightness", "亮度", -48, 48, 0, 0, "st"},
    {"filterVelocity", "力度→截止", -48, 48, 0, 0, "st"},
    {"pedal", "延音踏板", 0, 1, 1, 1, "", "忽略|响应"},
    {"releaseTriggers", "释放采样", 0, 1, 1, 1, "", "关|开"},
    {"releaseGain", "释放采样音量", -48, 12, 0, 0, "dB"},
    {"roundRobin", "轮换", 0, 2, 0, 1, "", "文件顺序|随机|关闭"},
    {"startOffset", "起点偏移", 0, 1000, 0, 0, "ms"},
    {"interpolation", "插值", 0, 1, 1, 1, "", "线性|三次"},
};
static_assert(std::size(specs) == parameterCount);
constexpr float silence = 1.0e-5f;  // -100 dB
float decayFactor(double seconds, double rate) { return (float)std::pow(10.0, -5.0 / std::max(1.0, seconds * rate)); }
inline float choice(const Settings& s, Parameter p) { return std::round(s[(size_t)p]); }

struct Env {
    enum Stage { idle, delay, attack, hold, decay, sustain, release, done };
    Stage stage = idle;
    float level = 0, target = 1, attackStep = 1, decayStep = 0, releaseStep = 0, releaseSeconds = 0;
    int64_t remaining = 0, holdSamples = 0;
    bool linear = false;  // decay/release subtract full scale per stage time instead of 100 dB per stage time
    void start(const Envelope& e, double rate, float holdScale = 1, float decayScale = 1) noexcept {
        level = jlimit(0.0f, 1.0f, e.start / 100.0f);
        target = jlimit(0.0f, 1.0f, e.sustain / 100.0f);
        linear = e.linear;
        attackStep = e.attack > 0 ? (float)((1.0 - level) / std::max(1.0, e.attack * rate)) : 1.0f;
        holdSamples = (int64_t)std::llround(std::max(0.0f, e.hold * holdScale) * rate);
        const auto decaySeconds = e.decay * decayScale;
        decayStep = linear ? (decaySeconds > 0 ? (float)(1.0 / std::max(1.0, decaySeconds * rate)) : 1.0f)
                           : (decaySeconds > 0 ? decayFactor(decaySeconds, rate) : 0.0f);
        releaseSeconds = e.release;
        remaining = (int64_t)std::llround(std::max(0.0f, e.delay) * rate);
        stage = remaining > 0 ? delay : attack;
    }
    void noteOff(float seconds, double rate) noexcept {
        if (stage == done || stage == idle) return;
        if (stage == delay) { stage = done; level = 0; return; }
        releaseStep = linear ? (float)(1.0 / std::max(1.0, std::max(.001f, seconds) * rate)) : decayFactor(std::max(.001f, seconds), rate);
        stage = release;
    }
    void noteOff(double rate) noexcept { noteOff(releaseSeconds, rate); }  // with the envelope's own release time
    float next() noexcept {
        switch (stage) {
            case delay: if (--remaining > 0) return 0; stage = attack; return 0;
            case attack:
                level += attackStep;
                if (level >= 1) { level = 1; stage = hold; remaining = holdSamples; }
                return level;
            case hold: if (remaining-- <= 0) stage = decay; return level;
            case decay:
                if (linear) level -= decayStep; else level *= decayStep;
                if (level <= target) { level = target; stage = target <= silence ? done : sustain; if (stage == done) level = 0; }
                return level;
            case sustain: return level;
            case release:
                if (linear) level -= releaseStep; else level *= releaseStep;
                if (level < silence) { level = 0; stage = done; }
                return level;
            case idle: case done: return 0;
        }
        return 0;
    }
};

// Zavalishin TPT state-variable filter (2-pole) and one-pole.
struct Svf {
    float a1 = 0, a2 = 0, a3 = 0, k = 1.4142f;
    void set(double cutoff, double q, double rate) noexcept {
        const auto g = std::tan(MathConstants<double>::pi * jlimit(10.0, rate * .45, cutoff) / rate);
        k = (float)(1 / std::max(.05, q));
        a1 = (float)(1 / (1 + g * (g + k))); a2 = (float)(g * a1); a3 = (float)(g * a2);
    }
};
struct SvfState { float s1 = 0, s2 = 0; };
inline float processSvf(const Svf& f, SvfState& s, float x, FilterType type) noexcept {
    const auto v3 = x - s.s2;
    const auto v1 = f.a1 * s.s1 + f.a2 * v3;
    const auto v2 = s.s2 + f.a2 * s.s1 + f.a3 * v3;
    s.s1 = 2 * v1 - s.s1; s.s2 = 2 * v2 - s.s2;
    switch (type) {
        case FilterType::hpf2: case FilterType::hpf4: return x - f.k * v1 - v2;
        case FilterType::bpf2: return f.k * v1;
        case FilterType::brf2: return x - f.k * v1;
        default: return v2;
    }
}
struct OnePole { float G = 0; };
inline float processOnePole(const OnePole& f, float& s, float x, bool high) noexcept {
    const auto v = (x - s) * f.G;
    const auto low = v + s;
    s = low + v;
    return high ? x - low : low;
}
inline float hermite(float y0, float y1, float y2, float y3, float t) noexcept {
    const auto c1 = .5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2 * y2 - .5f * y3, c3 = .5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}
}

std::span<const ParameterSpec> parameterSpecs() { return specs; }
const Settings& defaultSettings() {
    static const Settings values = [] { Settings s{}; for (size_t i = 0; i < s.size(); ++i) s[i] = specs[i].initial; return s; }();
    return values;
}
int parameterIndex(std::string_view id) {
    for (size_t i = 0; i < std::size(specs); ++i) if (id == specs[i].id) return (int)i;
    return -1;
}

// ---------------- disk streaming ----------------
class StreamPool : private Thread {
public:
    StreamPool(int count, int frames) : Thread("afm multisample streaming"), capacity(frames), slots((size_t)count) {
        for (auto& slot : slots) slot.ring.assign((size_t)capacity * 2, 0.0f);
        startThread(Priority::high);
    }
    ~StreamPool() override { stopThread(4000); }
    int acquire(const SampleData* sample, int64_t start) noexcept {
        for (size_t i = 0; i < slots.size(); ++i) {
            auto& slot = slots[i];
            if (slot.state.load(std::memory_order_acquire) != free) continue;
            slot.sample = sample; slot.start = start;
            slot.written.store(start, std::memory_order_relaxed);
            slot.read.store(start, std::memory_order_relaxed);
            slot.state.store(requested, std::memory_order_release);
            return (int)i;
        }
        return -1;
    }
    void release(int index) noexcept {
        if (index < 0) return;
        auto& state = slots[(size_t)index].state;
        int expected = requested;
        if (!state.compare_exchange_strong(expected, free, std::memory_order_acq_rel)) state.store(cancel, std::memory_order_release);
    }
    void setRead(int index, int64_t frame) noexcept { slots[(size_t)index].read.store(frame, std::memory_order_release); }
    // Reads one frame; with wait (offline render) blocks until the disk thread has it.
    bool fetch(int index, int64_t frame, float& left, float& right, bool wait) noexcept {
        auto& slot = slots[(size_t)index];
        auto written = slot.written.load(std::memory_order_acquire);
        if (frame >= written && wait) {
            for (int tries = 0; tries < 20000 && frame >= written; ++tries) {
                if (slot.state.load(std::memory_order_acquire) == cancel) break;
                std::this_thread::sleep_for(std::chrono::microseconds(250));
                written = slot.written.load(std::memory_order_acquire);
            }
        }
        if (frame >= written || frame < slot.start || frame < written - capacity) return false;
        const auto at = (size_t)(frame % capacity) * 2;
        left = slot.ring[at]; right = slot.ring[at + 1];
        return true;
    }
    bool idle() const noexcept {
        return std::all_of(slots.begin(), slots.end(), [](const Slot& s) { return s.state.load(std::memory_order_acquire) == free; });
    }
    int size() const noexcept { return (int)slots.size(); }
private:
    enum State { free, requested, active, cancel };
    struct Slot {
        std::atomic<int> state{free};
        const SampleData* sample = nullptr;
        int64_t start = 0;
        std::atomic<int64_t> written{0}, read{0};
        std::vector<float> ring;
        std::unique_ptr<AudioFormatReader> reader;
    };
    void run() override {
        AudioFormatManager formats;
        formats.registerBasicFormats();
        AudioBuffer<float> chunk(2, 4096);
        while (!threadShouldExit()) {
            bool busy = false;
            for (auto& slot : slots) {
                auto state = slot.state.load(std::memory_order_acquire);
                if (state == cancel) { slot.reader.reset(); slot.state.store(free, std::memory_order_release); continue; }
                if (state == requested) {
                    int expected = requested;
                    if (!slot.state.compare_exchange_strong(expected, active, std::memory_order_acq_rel)) continue;
                    slot.reader.reset(formats.createReaderFor(File(slot.sample->path)));
                    state = active;
                }
                if (state != active || !slot.reader) continue;
                const auto* sample = slot.sample;
                for (;;) {
                    const auto written = slot.written.load(std::memory_order_relaxed);
                    const auto limit = std::min<int64_t>(sample->frames, slot.read.load(std::memory_order_acquire) + capacity);
                    if (written >= limit || slot.state.load(std::memory_order_acquire) != active || threadShouldExit()) break;
                    const auto count = (int)std::min<int64_t>(chunk.getNumSamples(), limit - written);
                    slot.reader->read(&chunk, 0, count, written, true, sample->channels > 1);
                    const auto* l = chunk.getReadPointer(0);
                    const auto* r = sample->channels > 1 ? chunk.getReadPointer(1) : l;
                    for (int i = 0; i < count; ++i) {
                        const auto at = (size_t)((written + i) % capacity) * 2;
                        slot.ring[at] = l[i]; slot.ring[at + 1] = r[i];
                    }
                    slot.written.store(written + count, std::memory_order_release);
                    busy = true;
                }
            }
            if (!busy) wait(1);
        }
    }
    const int64_t capacity;
    std::vector<Slot> slots;
};

// ---------------- voices ----------------
struct MultisampleEngine::Voice {
    const Region* region = nullptr;
    const SampleData* sample = nullptr;
    Env amp, filterEnv;
    int key = 0, velocity = 0, stream = -1, regionIndex = 0;
    uint64_t age = 0, started = 0;
    bool active = false, keyDown = false, sustained = false, releaseTrigger = false, dying = false, looping = false;
    double position = 0;
    int64_t end = 0, loopStart = 0, loopEnd = 0;
    LoopMode loop = LoopMode::none;
    float staticDb = 0, velocityGain = 1, gainLeft = 0, gainRight = 0, releaseTime = 0, startDelaySamples = 0;
    float pitchCents = 0;  // static part (key tracking, tune, transposes)
    // LFOs and pitch envelope, evaluated every 16 samples: pitch steps, the LFO gain ramps across the 16 samples.
    struct LfoState { bool active = false; double phase = 0, increment = 0; int64_t age = 0, delay = 0, fade = 0; };
    LfoState lfo[3];
    Env pitchEnv;
    bool modulated = false;
    int modTick = 0;
    float pitchFactor = 1, lfoGain = 1, lfoGainStep = 0, modCutoffCents = 0;
    void modulate(float pitchEnvelope) noexcept {
        float volumeDb = 0, cents = region->pitchEnvelopeDepth * pitchEnvelope, cutoffCents = 0;
        for (size_t i = 0; i < 3; ++i) {
            auto& o = lfo[i];
            if (!o.active) continue;
            if (o.age >= o.delay) {
                const auto p = (float)o.phase;  // triangle: 0 -> +1 -> -1 -> 0
                const auto shape = p < .25f ? 4 * p : p < .75f ? 2 - 4 * p : 4 * p - 4;
                const auto value = shape * (o.fade > 0 ? std::min(1.0f, (float)(o.age - o.delay) / (float)o.fade) : 1.0f);
                const auto& spec = region->lfos[i];
                volumeDb += value * spec.volume; cents += value * spec.pitch; cutoffCents += value * spec.cutoff;
                o.phase += o.increment * 16;
                o.phase -= std::floor(o.phase);
            }
            o.age += 16;
        }
        pitchFactor = (float)std::exp2(cents / 1200.0);
        lfoGainStep = (Decibels::decibelsToGain(volumeDb, -144.0f) - lfoGain) / 16.0f;
        modCutoffCents = cutoffCents;
    }
    // Filter: cutoff in Hz before envelope/brightness modulation; recomputed every 16 samples.
    FilterType filter = FilterType::none;
    float cutoffHz = 0, q = .7071f, envelopeDepth = 0;
    Svf svf[2];
    OnePole onePole;
    SvfState state[2][2];
    float poleState[2]{};
    int filterTick = 0;
};

MultisampleEngine::MultisampleEngine() : voices(maxVoices + extraVoices) { cc.fill(0); noteKey.fill(-1); }
MultisampleEngine::~MultisampleEngine() { reset(); }

void MultisampleEngine::prepare(double sampleRate, int) {
    const SpinLock::ScopedLockType guard(lock);
    rate = sampleRate;
    for (auto& voice : voices) { voice.active = false; if (streams) streams->release(voice.stream); voice.stream = -1; }
}

std::shared_ptr<const Instrument> MultisampleEngine::setInstrument(std::shared_ptr<const Instrument> next) {
    const bool needsStreams = next && next->streamedSamples > 0 && !streams;
    std::unique_ptr<StreamPool> pool = needsStreams ? std::make_unique<StreamPool>(160, streamCapacity) : nullptr;
    std::shared_ptr<const Instrument> previous;
    {
        const SpinLock::ScopedLockType guard(lock);
        for (auto& voice : voices) { voice.active = false; if (streams) streams->release(voice.stream); voice.stream = -1; }
        previous = std::move(current);
        current = std::move(next);
        if (pool) streams = std::move(pool);
        sequence.assign(current ? current->regions.size() : 0, 0);
        cc = current ? current->initialCc : std::array<float, 128>{};
        currentSwitch = current ? current->keyswitchDefault : -1;
        held.fill(false); pendingRelease.fill(false); heldCount = 0; pedalDown = false;
    }
    // The disk thread may still be reading the old instrument's files for a few milliseconds.
    for (int i = 0; streams && !streams->idle() && i < 2000; ++i) Thread::sleep(1);
    return previous;
}

void MultisampleEngine::reset() noexcept {
    const SpinLock::ScopedLockType guard(lock);
    for (auto& voice : voices) { voice.active = false; if (streams) streams->release(voice.stream); voice.stream = -1; }
    held.fill(false); pendingRelease.fill(false); heldCount = 0;
}

int MultisampleEngine::activeVoices() const noexcept {
    return (int)std::count_if(voices.begin(), voices.end(), [](const Voice& v) { return v.active; });
}
std::array<uint8_t, 128> MultisampleEngine::keyStates() const noexcept {
    std::array<uint8_t, 128> result{};
    for (int k = 0; k < 128; ++k) if (held[(size_t)k]) result[(size_t)k] |= 1;
    for (const auto& voice : voices) if (voice.active && !voice.dying && isPositiveAndBelow(voice.key, 128)) result[(size_t)voice.key] |= 2;
    return result;
}

float MultisampleEngine::modulation(const Region& region, CcTarget target) const noexcept {
    float sum = 0;
    for (const auto& mod : region.modulations)
        if (mod.target == target && target != CcTarget::amplitude) sum += mod.amount * curveValue(*current, mod.curve, cc[(size_t)mod.cc]);
    return sum;
}

void MultisampleEngine::stopVoice(Voice& voice, OffMode mode, float time) noexcept {
    if (!voice.active || voice.dying) return;
    voice.dying = true;
    voice.amp.noteOff(mode == OffMode::fast ? .006f : mode == OffMode::time ? time : voice.releaseTime, rate);
    voice.filterEnv.noteOff(rate); voice.pitchEnv.noteOff(rate);
}

void MultisampleEngine::releaseVoice(Voice& voice, const Settings&) noexcept {
    if (!voice.active || voice.loop == LoopMode::oneShot) return;
    voice.keyDown = voice.sustained = false;
    voice.amp.noteOff(voice.releaseTime, rate);
    voice.filterEnv.noteOff(rate); voice.pitchEnv.noteOff(rate);
    if (voice.loop == LoopMode::sustain) voice.looping = false;
}

void MultisampleEngine::startVoice(const Region& region, int key, int noteVelocity, bool releaseTrigger, float, const Settings& s) noexcept {
    const auto& sample = *current->samples[(size_t)region.sample];
    if (sample.frames <= 0) return;
    // Choking: group/off_by, note polyphony, group polyphony, then the host polyphony.
    int sameNote = 0, sameGroup = 0, alive = 0;
    Voice *oldestNote = nullptr, *oldestGroup = nullptr, *oldest = nullptr;
    for (auto& v : voices) {
        if (!v.active || v.dying) continue;
        if (v.region->hasOffBy && v.region->offBy == region.group) { stopVoice(v, v.region->offMode, v.region->offTime); continue; }
        ++alive;
        if (!oldest || v.age < oldest->age) oldest = &v;
        if (v.region->group == region.group) {
            ++sameGroup;
            if (!oldestGroup || v.age < oldestGroup->age) oldestGroup = &v;
            if (v.key == key && v.releaseTrigger == releaseTrigger) { ++sameNote; if (!oldestNote || v.age < oldestNote->age) oldestNote = &v; }
        }
    }
    if (region.notePolyphony > 0 && sameNote >= region.notePolyphony && oldestNote) { stopVoice(*oldestNote, oldestNote->region->offMode, oldestNote->region->offTime); --alive; }
    if (region.polyphony > 0 && sameGroup >= region.polyphony && oldestGroup && !oldestGroup->dying) { stopVoice(*oldestGroup, oldestGroup->region->offMode, oldestGroup->region->offTime); --alive; }
    if (alive >= (int)choice(s, polyphony) && oldest && !oldest->dying) stopVoice(*oldest, OffMode::fast, 0);
    Voice* slot = nullptr;
    for (auto& v : voices) if (!v.active) { slot = &v; break; }
    if (!slot) {  // steal the quietest dying voice, else the oldest
        for (auto& v : voices) if (v.dying && (!slot || v.amp.level < slot->amp.level)) slot = &v;
        if (!slot) for (auto& v : voices) if (!slot || v.age < slot->age) slot = &v;
        if (streams) streams->release(slot->stream);
        slot->stream = -1;
    }
    auto& v = *slot;
    v = Voice{};
    v.region = &region; v.sample = &sample; v.key = key; v.velocity = noteVelocity;
    v.regionIndex = (int)(&region - current->regions.data());
    v.age = ++serial; v.started = now; v.active = true; v.keyDown = !releaseTrigger; v.releaseTrigger = releaseTrigger;
    v.loop = region.loopMode;
    v.looping = v.loop == LoopMode::continuous || v.loop == LoopMode::sustain;
    v.end = std::min(region.end, sample.frames - 1);
    v.loopStart = region.loopStart; v.loopEnd = region.loopEnd;
    const auto startFrames = (double)region.offset + modulation(region, CcTarget::offset) + choice(s, startOffset) * .001 * sample.rate;
    v.position = jlimit(0.0, (double)v.end, startFrames);
    // Pitch: key tracking around the key centre, tune, transpose and the host fine tune.
    v.pitchCents = (float)(key - region.keycenter) * region.keytrack + region.tune + region.transpose * 100.0f + s[tune]
        + modulation(region, CcTarget::pitch);
    // Gain: velocity curve scaled by amp_veltrack (and the host sensitivity), level in dB.
    const auto vel = region.fixedVelocity > 0 ? region.fixedVelocity : noteVelocity;
    auto curve = [&](int x) {
        const auto& points = region.velocityCurve;
        if (points.empty()) { const auto n = x / 127.0f; return n * n; }
        std::pair<int, float> low{0, 0.0f}, high{127, 1.0f};
        for (const auto& p : points) { if (p.first <= x) low = p; if (p.first >= x) { high = p; break; } }
        return high.first == low.first ? low.second : low.second + (high.second - low.second) * (x - low.first) / (float)(high.first - low.first);
    };
    const auto track = jlimit(-1.0f, 1.0f, (region.ampVeltrack + modulation(region, CcTarget::ampVeltrack)) / 100.0f * s[velocity]);
    v.velocityGain = jlimit(0.0f, 1.0f, track >= 0 ? 1 - track + track * curve(vel) : 1 + track + (-track) * curve(std::max(1, 128 - vel)));
    v.staticDb = region.volume;
    if (releaseTrigger) v.staticDb += s[releaseGain] - region.rtDecay * (float)((now - keyOnTime[(size_t)key]) / rate);
    // Envelopes.
    Envelope e = region.amp;
    if (choice(s, ampMode) >= 1) {
        e = {0, 0, s[attack] * .001f, s[hold] * .001f, s[decay] * .001f, s[sustain], s[release] * .001f};
    } else {
        e.delay += modulation(region, CcTarget::delay);
        e.attack = std::max(0.0f, e.attack + modulation(region, CcTarget::attack)) * s[attackScale];
        e.hold = std::max(0.0f, e.hold + modulation(region, CcTarget::hold));
        e.decay = std::max(0.0f, e.decay + modulation(region, CcTarget::decay)) * s[decayScale];
        e.sustain = jlimit(0.0f, 100.0f, e.sustain + modulation(region, CcTarget::sustain));
        e.release = std::max(0.0f, e.release + modulation(region, CcTarget::release)) * s[releaseScale];
    }
    e.delay += region.delay;
    const auto holdScale = (float)std::exp2(region.keyToHold * (60 - key) / 1200.0), decayScale = (float)std::exp2(region.keyToDecay * (60 - key) / 1200.0);
    v.amp.start(e, rate, holdScale, decayScale);
    v.releaseTime = e.release;
    // Filter.
    const auto mode = (int)choice(s, filterMode);
    const auto velocityCents = s[filterVelocity] * 100 * vel / 127.0f;
    if (mode == 0 && region.filter != FilterType::none && region.cutoff > 0) {
        v.filter = region.filter;
        v.cutoffHz = region.cutoff * (float)std::exp2((region.filterKeytrack * (key - region.filterKeycenter) + region.filterVeltrack * vel / 127.0f
            + velocityCents) / 1200.0);
        v.q = .70710678f * std::pow(10.0f, (region.resonance + modulation(region, CcTarget::resonance)) / 20.0f);
        v.envelopeDepth = region.filterEnvelopeDepth;
        v.filterEnv.start(region.filterEnvelope, rate);
    } else if (mode >= 2) {
        static constexpr FilterType types[]{FilterType::lpf2, FilterType::lpf4, FilterType::hpf2, FilterType::hpf4, FilterType::bpf2, FilterType::brf2};
        v.filter = types[jlimit(0, 5, mode - 2)];
        v.cutoffHz = s[cutoff] * (float)std::exp2((s[keytrack] * (key - 60) + velocityCents) / 1200.0);
        v.q = .70710678f * std::pow(10.0f, s[resonance] / 20.0f);
    }
    v.filterTick = 0;
    // LFOs and pitch envelope.
    v.modulated = false;
    for (size_t i = 0; i < 3; ++i) {
        const auto& o = region.lfos[i];
        v.lfo[i] = {};
        if (o.freq <= 0 || (o.volume == 0 && o.pitch == 0 && o.cutoff == 0)) continue;
        v.lfo[i] = {true, 0.0, o.freq / rate, 0, (int64_t)std::llround(o.delay * rate), (int64_t)std::llround(o.fade * rate)};
        v.modulated = true;
    }
    v.pitchEnv = {};
    if (region.pitchEnvelopeDepth != 0) { v.pitchEnv.start(region.pitchEnvelope, rate); v.modulated = true; }
    v.modTick = 0; v.pitchFactor = 1; v.lfoGain = 1; v.lfoGainStep = 0; v.modCutoffCents = 0;
    v.gainLeft = v.gainRight = -1;  // first block jumps to the target
    if (sample.streamed() && streams) v.stream = streams->acquire(&sample, std::max<int64_t>(sample.resident, (int64_t)v.position));
}

void MultisampleEngine::startRegions(int key, int velocity, Trigger kind, const Settings& s) noexcept {
    if (!current) return;
    const auto mode = (int)choice(s, roundRobin);
    const auto event = (random = random * 1664525u + 1013904223u) >> 8;
    const auto randomValue = (float)(event & 0xffff) / 65536.0f;
    const bool first = heldCount <= 1;
    const auto& regions = current->regions;
    for (size_t i = 0; i < regions.size(); ++i) {
        const auto& r = regions[i];
        const bool release = r.trigger == Trigger::release || r.trigger == Trigger::releaseKey;
        if (kind == Trigger::attack) {
            if (release || (r.trigger == Trigger::first && !first) || (r.trigger == Trigger::legato && first)) continue;
        } else if (!release || (kind == Trigger::releaseKey) != (r.trigger == Trigger::releaseKey)) continue;
        if (r.loKey < 0 || key < r.loKey || key > r.hiKey || velocity < r.loVel || velocity > r.hiVel) continue;
        if (r.swLast >= 0 && r.swLast != currentSwitch) continue;
        bool ok = true;
        for (const auto& c : r.conditions) if (cc[(size_t)c.cc] < c.low - 1.0e-4f || cc[(size_t)c.cc] > c.high + 1.0e-4f) ok = false;
        if (!ok) continue;
        const auto counter = sequence[i]++;
        if (r.seqLength > 1) {
            const auto position = mode == 0 ? counter % r.seqLength : mode == 1 ? (int)((event >> 4) % (uint32_t)r.seqLength) : 0;
            if (position != r.seqPosition - 1) continue;
        }
        if (randomValue < r.loRand || (randomValue >= r.hiRand && r.hiRand < 1)) continue;
        startVoice(r, key, velocity, kind != Trigger::attack, randomValue, s);
    }
}

void MultisampleEngine::noteOn(int note, float velocityValue, const Settings& s) noexcept {
    if (velocityValue <= 0) { noteOff(note, s); return; }
    const SpinLock::ScopedTryLockType guard(lock);
    if (!guard.isLocked() || !current) return;
    const auto key = note + current->noteOffset + (int)choice(s, transpose);
    if (!isPositiveAndBelow(key, 128)) return;
    if (isPositiveAndBelow(note, 128)) noteKey[(size_t)note] = (int16_t)key;
    const auto velocity = jlimit(1, 127, roundToInt(velocityValue * 127));
    if (current->keyswitchLow >= 0 && key >= current->keyswitchLow && key <= current->keyswitchHigh) currentSwitch = key;
    if (!held[(size_t)key]) ++heldCount;
    held[(size_t)key] = true;
    pendingRelease[(size_t)key] = false;
    keyVelocity[(size_t)key] = (uint8_t)velocity;
    keyOnTime[(size_t)key] = now;
    startRegions(key, velocity, Trigger::attack, s);
}

void MultisampleEngine::releaseKey(int key, const Settings& s) noexcept {
    for (auto& v : voices) {
        if (!v.active || v.key != key || !v.keyDown || v.releaseTrigger) continue;
        if (pedalDown) { v.keyDown = false; v.sustained = true; }
        else releaseVoice(v, s);
    }
}

void MultisampleEngine::noteOff(int note, const Settings& s) noexcept {
    const SpinLock::ScopedTryLockType guard(lock);
    if (!guard.isLocked() || !current) return;
    const auto key = isPositiveAndBelow(note, 128) && noteKey[(size_t)note] >= 0 ? (int)noteKey[(size_t)note]
        : note + current->noteOffset + (int)choice(s, transpose);
    if (isPositiveAndBelow(note, 128)) noteKey[(size_t)note] = -1;
    if (!isPositiveAndBelow(key, 128) || !held[(size_t)key]) return;
    held[(size_t)key] = false;
    heldCount = std::max(0, heldCount - 1);
    releaseKey(key, s);
    if (choice(s, releaseTriggers) >= 1) {
        startRegions(key, keyVelocity[(size_t)key], Trigger::releaseKey, s);
        if (pedalDown) pendingRelease[(size_t)key] = true;
        else startRegions(key, keyVelocity[(size_t)key], Trigger::release, s);
    }
}

void MultisampleEngine::controller(int number, float value, const Settings& s) noexcept {
    const SpinLock::ScopedTryLockType guard(lock);
    if (!guard.isLocked() || !isPositiveAndBelow(number, 128)) return;
    const auto previous = cc[(size_t)number];
    cc[(size_t)number] = jlimit(0.0f, 1.0f, value);
    if (!current) return;
    if (number == 64) {
        const bool down = choice(s, pedal) >= 1 && value >= .5f;
        if (down != pedalDown) {
            pedalDown = down;
            if (!down) {
                for (int key = 0; key < 128; ++key) if (pendingRelease[(size_t)key]) {
                    pendingRelease[(size_t)key] = false;
                    if (!held[(size_t)key] && choice(s, releaseTriggers) >= 1) startRegions(key, keyVelocity[(size_t)key], Trigger::release, s);
                }
                for (auto& v : voices) if (v.active && v.sustained && !held[(size_t)v.key]) releaseVoice(v, s);
            }
        }
    }
    // CC-triggered regions (on_locc/on_hicc), e.g. pedal noises.
    if (std::abs(previous - value) < 1.0e-6f) return;
    for (const auto& r : current->regions) {
        if (r.ccTriggers.empty()) continue;
        bool hit = false, ok = true;
        for (const auto& t : r.ccTriggers) {
            if (t.cc == number) hit = true;
            if (cc[(size_t)t.cc] < t.low - 1.0e-4f || cc[(size_t)t.cc] > t.high + 1.0e-4f) ok = false;
        }
        for (const auto& c : r.conditions) if (cc[(size_t)c.cc] < c.low - 1.0e-4f || cc[(size_t)c.cc] > c.high + 1.0e-4f) ok = false;
        if (hit && ok && (r.swLast < 0 || r.swLast == currentSwitch)) {
            random = random * 1664525u + 1013904223u;
            const auto randomValue = (float)((random >> 8) & 0xffff) / 65536.0f;
            if (randomValue < r.loRand || (randomValue >= r.hiRand && r.hiRand < 1)) continue;
            startVoice(r, jlimit(0, 127, r.keycenter), 127, true, randomValue, s);
        }
    }
}

void MultisampleEngine::allNotesOff() noexcept {
    const SpinLock::ScopedTryLockType guard(lock);
    if (!guard.isLocked()) return;
    for (auto& v : voices) if (v.active && v.loop != LoopMode::oneShot) {
        v.keyDown = v.sustained = false;
        v.amp.noteOff(v.releaseTime, rate); v.filterEnv.noteOff(rate); v.pitchEnv.noteOff(rate);
        if (v.loop == LoopMode::sustain) v.looping = false;
    }
    held.fill(false); pendingRelease.fill(false); heldCount = 0;
}

void MultisampleEngine::renderVoice(Voice& v, float* left, float* right, int frames, const Settings& s) noexcept {
    const auto& region = *v.region;
    const auto& sample = *v.sample;
    // Per-block parameters: level, pan, width, pitch (bend), with gain ramped across the block.
    float amplitude = region.amplitude / 100.0f;
    for (const auto& mod : region.modulations)
        if (mod.target == CcTarget::amplitude) amplitude *= mod.amount / 100.0f * curveValue(*current, mod.curve, cc[(size_t)mod.cc]);
    const auto db = v.staticDb + s[gain] + modulation(region, CcTarget::volume);
    const auto level = Decibels::decibelsToGain(db, -144.0f) * amplitude * v.velocityGain;
    const auto panValue = jlimit(-1.0f, 1.0f, (region.pan + modulation(region, CcTarget::pan)) / 100.0f + s[pan]);
    const auto targetLeft = level * std::sqrt(std::min(1.0f, 1 - panValue)), targetRight = level * std::sqrt(std::min(1.0f, 1 + panValue));
    if (v.gainLeft < 0) { v.gainLeft = targetLeft; v.gainRight = targetRight; }
    const auto stepLeft = (targetLeft - v.gainLeft) / (float)frames, stepRight = (targetRight - v.gainRight) / (float)frames;
    const auto widthValue = jlimit(0.0f, 2.0f, region.width / 100.0f * s[width]);
    const auto bendCents = bend >= 0 ? bend * s[bendRange] * 100 * region.bendUp / 200.0f : -bend * s[bendRange] * 100 * region.bendDown / 200.0f;
    const auto increment = std::exp2((v.pitchCents + bendCents) / 1200.0) * sample.rate / rate;
    const bool cubic = choice(s, interpolation) >= 1;
    const bool stereo = sample.channels > 1;
    const auto brightnessFactor = std::exp2(s[brightness] / 12.0f + modulation(region, CcTarget::cutoff) / 1200.0f);
    bool underrun = false;
    if (v.stream >= 0) streams->setRead(v.stream, std::max<int64_t>(sample.resident, (int64_t)v.position - 2));
    const auto fetch = [&](int64_t i, float& l, float& r) noexcept {
        if (i < 0 || i > v.end) { l = r = 0; return; }
        if (v.looping && i > v.loopEnd) i = v.loopStart + (i - v.loopStart) % (v.loopEnd - v.loopStart + 1);
        if (i < sample.resident) {
            l = sample.data[0][(size_t)i];
            r = stereo ? sample.data[1][(size_t)i] : l;
            return;
        }
        if (v.stream < 0 || !streams->fetch(v.stream, i, l, r, offline)) { l = r = 0; underrun = true; }
    };
    for (int n = 0; n < frames; ++n) {
        if (v.amp.stage == Env::delay) { v.amp.next(); continue; }
        const auto envelope = v.amp.next();
        if (v.amp.stage == Env::done) { v.active = false; break; }
        if (v.modulated) {
            const auto pitchEnvelope = v.pitchEnv.next();
            if (v.modTick-- <= 0) { v.modTick = 15; v.modulate(pitchEnvelope); }
            v.lfoGain += v.lfoGainStep;
        }
        const auto index = (int64_t)std::floor(v.position);
        const auto t = (float)(v.position - (double)index);
        float l1, r1, l2, r2;
        fetch(index, l1, r1); fetch(index + 1, l2, r2);
        float l, r;
        if (cubic) {
            float l0, r0, l3, r3;
            fetch(index - 1, l0, r0); fetch(index + 2, l3, r3);
            l = hermite(l0, l1, l2, l3, t); r = stereo ? hermite(r0, r1, r2, r3, t) : l;
        } else { l = l1 + t * (l2 - l1); r = stereo ? r1 + t * (r2 - r1) : l; }
        if (stereo && widthValue != 1) {
            const auto mid = (l + r) * .5f, side = (l - r) * .5f * widthValue;
            l = mid + side; r = mid - side;
        }
        if (v.filter != FilterType::none) {
            const auto env = v.filterEnv.next();
            if (v.filterTick-- <= 0) {
                v.filterTick = 15;
                const auto hz = (double)v.cutoffHz * brightnessFactor * std::exp2((v.envelopeDepth * env + v.modCutoffCents) / 1200.0);
                if (v.filter == FilterType::lpf1 || v.filter == FilterType::hpf1) {
                    const auto g = std::tan(MathConstants<double>::pi * jlimit(10.0, rate * .45, hz) / rate);
                    v.onePole.G = (float)(g / (1 + g));
                } else if (v.filter == FilterType::lpf4 || v.filter == FilterType::hpf4) {
                    const auto resonanceGain = v.q / .70710678;
                    v.svf[0].set(hz, .54119610, rate); v.svf[1].set(hz, 1.3065630 * resonanceGain, rate);
                } else v.svf[0].set(hz, v.q, rate);
            }
            const auto apply = [&](int c, float x) {
                switch (v.filter) {
                    case FilterType::lpf1: return processOnePole(v.onePole, v.poleState[c], x, false);
                    case FilterType::hpf1: return processOnePole(v.onePole, v.poleState[c], x, true);
                    case FilterType::lpf4: case FilterType::hpf4:
                        return processSvf(v.svf[1], v.state[c][1], processSvf(v.svf[0], v.state[c][0], x, v.filter), v.filter);
                    default: return processSvf(v.svf[0], v.state[c][0], x, v.filter);
                }
            };
            l = apply(0, l);
            r = stereo ? apply(1, r) : l;
        }
        v.gainLeft += stepLeft; v.gainRight += stepRight;
        left[n] += l * envelope * v.lfoGain * v.gainLeft;
        right[n] += r * envelope * v.lfoGain * v.gainRight;
        v.position += increment * v.pitchFactor;
        if (v.looping && v.position >= (double)v.loopEnd + 1) v.position -= (double)(v.loopEnd - v.loopStart + 1);
        if (v.position > (double)v.end + 1) { v.active = false; break; }
    }
    v.gainLeft = targetLeft; v.gainRight = targetRight;
    if (underrun) underrunCount.fetch_add(1, std::memory_order_relaxed);
    if (!v.active && streams) { streams->release(v.stream); v.stream = -1; }
}

void MultisampleEngine::render(float* left, float* right, int frames, const Settings& s) noexcept {
    std::fill(left, left + frames, 0.0f);
    std::fill(right, right + frames, 0.0f);
    const SpinLock::ScopedTryLockType guard(lock);
    if (!guard.isLocked()) return;
    if (current) for (auto& voice : voices) if (voice.active) renderVoice(voice, left, right, frames, s);
    now += (uint64_t)frames;
    float blockPeak = 0;
    for (int i = 0; i < frames; ++i) blockPeak = std::max({blockPeak, std::abs(left[i]), std::abs(right[i])});
    telemetryPeak = blockPeak;
}
}
