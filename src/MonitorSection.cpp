#include "MonitorSection.h"
#include "Commands.h"
#include "ChannelStrip.h"
#include <tracktion_graph/tracktion_graph/tracktion_TestUtilities.h>
#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace afm {
using namespace juce;

namespace {
enum class Mode { stereo, mono, side, left, right, swap };
const StringArray modeNames{"stereo", "mono", "side", "left", "right", "swap"};
constexpr double fadeSeconds = 0.01;            // mode / reference / gain changes ramp over 10 ms
constexpr double blockSeconds = 0.4, hopSeconds = 0.1;
constexpr int maxHistoryBlocks = 10 * 60 * 60;   // one hour of 100 ms hops for the live mix loudness
constexpr double maxReferenceSeconds = 20 * 60;

struct KWeight {
    struct Biquad { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    Biquad shelf, highpass;
    std::array<std::array<double, 2>, 2> shelfState{}, hpState{};

    void prepare(double rate) noexcept {
        rate = std::max(8000.0, rate);
        const double k = std::tan(MathConstants<double>::pi * 1681.974450955533 / rate);
        const double vh = std::pow(10.0, 3.999843853973347 / 20.0), vb = std::pow(vh, 0.4996667741545416);
        const double q = 0.7071752369554196, den = 1.0 + k / q + k * k;
        shelf = {(vh + vb * k / q + k * k) / den, 2.0 * (k * k - vh) / den, (vh - vb * k / q + k * k) / den,
                 2.0 * (k * k - 1.0) / den, (1.0 - k / q + k * k) / den};
        const double h = std::tan(MathConstants<double>::pi * 38.13547087602444 / rate);
        const double hq = 0.5003270373238773, hden = 1.0 + h / hq + h * h;
        highpass = {1.0 / hden, -2.0 / hden, 1.0 / hden, 2.0 * (h * h - 1.0) / hden, (1.0 - h / hq + h * h) / hden};
        shelfState = {}; hpState = {};
    }
    static double run(const Biquad& c, std::array<double, 2>& z, double x) noexcept {
        const double y = c.b0 * x + z[0];
        z[0] = c.b1 * x - c.a1 * y + z[1];
        z[1] = c.b2 * x - c.a2 * y;
        return y;
    }
    double process(int channel, double x) noexcept {
        return run(highpass, hpState[(size_t)channel], run(shelf, shelfState[(size_t)channel], x));
    }
};

double toLufs(double energy) { return energy > 1.0e-12 ? -0.691 + 10.0 * std::log10(energy) : -120.0; }

double gatedLoudness(const std::vector<double>& blocks) {
    double sum = 0; int count = 0;
    for (auto e : blocks) if (toLufs(e) > -70.0) { sum += e; ++count; }
    if (count == 0) return -120.0;
    const double relative = toLufs(sum / count) - 10.0;
    sum = 0; count = 0;
    for (auto e : blocks) if (toLufs(e) > -70.0 && toLufs(e) > relative) { sum += e; ++count; }
    return count == 0 ? -120.0 : toLufs(sum / count);
}

// Sums K-weighted power in 100 ms hops and emits a 400 ms block energy per hop.
struct BlockMeter {
    KWeight filter;
    int hopFrames = 4800, inHop = 0, hops = 0;
    double hopSum = 0;
    std::array<double, 4> recent{};
    void prepare(double rate) {
        filter.prepare(rate);
        hopFrames = std::max(1, (int)std::round(rate * hopSeconds));
        inHop = 0; hops = 0; hopSum = 0; recent = {};
    }
    // Returns true when a 400 ms block finished; its mean power is in `block`.
    bool add(double left, double right, double& block) noexcept {
        const double l = filter.process(0, left), r = filter.process(1, right);
        hopSum += l * l + r * r;
        if (++inHop < hopFrames) return false;
        recent[(size_t)(hops % 4)] = hopSum / hopFrames;
        hopSum = 0; inHop = 0; ++hops;
        if (hops < 4) return false;
        block = (recent[0] + recent[1] + recent[2] + recent[3]) / 4.0;
        return true;
    }
};

struct Reference {
    AudioBuffer<float> audio;     // stereo at `sampleRate`
    double sampleRate = 48000, lufs = -120, sourceRate = 48000;
    String name, path;
};

struct Realtime {
    std::atomic<int> mode{0};
    std::atomic<float> gain{1.0f}, referenceGain{1.0f};
    std::atomic<bool> referenceOn{false};
    std::atomic<double> referenceOffsetSeconds{0};
    std::atomic<Reference*> reference{nullptr};
    // Live mix loudness: the audio thread appends block energies, the message thread reads them.
    std::vector<double> history = std::vector<double>((size_t)maxHistoryBlocks);
    std::atomic<int> historyCount{0};
    std::atomic<bool> resetRequested{false};
    std::atomic<double> nodeSampleRate{0};
};

Realtime& realtime() { static Realtime state; return state; }

// Message-thread settings and the references kept alive until no audio callback can still hold them.
struct Controller : private Timer {
    String mode = "stereo";
    double levelDb = 0, dimDb = -20, offsetSeconds = 0;
    bool dim = false, cut = false, referenceOn = false, match = true;
    std::unique_ptr<Reference> current;
    std::vector<std::pair<std::unique_ptr<Reference>, uint32>> retired;
    double matchedGainDb = 0, mixLufs = -120;
    bool mixMeasured = false;

    void publish() {
        auto& rt = realtime();
        rt.mode.store(jmax(0, modeNames.indexOf(mode)), std::memory_order_relaxed);
        const double db = cut ? -200.0 : levelDb + (dim ? dimDb : 0.0);
        rt.gain.store(db <= -100.0 ? 0.0f : (float)Decibels::decibelsToGain(db), std::memory_order_relaxed);
        rt.referenceOn.store(referenceOn && current != nullptr, std::memory_order_relaxed);
        rt.referenceOffsetSeconds.store(offsetSeconds, std::memory_order_relaxed);
        rt.referenceGain.store((float)Decibels::decibelsToGain(match ? matchedGainDb : 0.0), std::memory_order_relaxed);
        if (current != nullptr && !isTimerRunning()) startTimer(250);
    }
    void retire(std::unique_ptr<Reference> old) {
        if (old) retired.emplace_back(std::move(old), Time::getMillisecondCounter());
    }
    void updateLoudness() {
        auto& rt = realtime();
        const int count = rt.historyCount.load(std::memory_order_acquire);
        if (count >= 30) {   // three seconds of programme before matching follows the mix
            std::vector<double> blocks(rt.history.begin(), rt.history.begin() + count);
            mixLufs = gatedLoudness(blocks);
            mixMeasured = mixLufs > -70.0;
        }
        if (current && mixMeasured) matchedGainDb = jlimit(-24.0, 24.0, mixLufs - current->lufs);
    }
    void timerCallback() override {
        updateLoudness();
        publish();
        const auto now = Time::getMillisecondCounter();
        retired.erase(std::remove_if(retired.begin(), retired.end(),
            [now](const auto& r) { return now - r.second > 2000; }), retired.end());
        if (current == nullptr && retired.empty()) stopTimer();
    }
};

// Never destroyed: a static Timer would be torn down after JUCE's timer thread at exit.
Controller& controller() { static auto* c = new Controller(); return *c; }

class MonitorNode final : public te::graph::Node {
public:
    MonitorNode(std::unique_ptr<Node> source, te::graph::PlayHead& head) : input(std::move(source)), playHead(head) {
        setOptimisations({te::graph::ClearBuffers::no, te::graph::AllocateAudioBuffer::yes});
    }
    te::graph::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        props.numberOfChannels = std::max(2, props.numberOfChannels);
        props.hasAudio = true;
        if (props.nodeID != 0) te::hash_combine(props.nodeID, (size_t)0x4d6f6e69746f72ull);
        return props;
    }
    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }

    void prepareToPlay(const te::graph::PlaybackInitialisationInfo& info) override {
        rate = info.sampleRate;
        step = (float)(1.0 / std::max(1.0, rate * fadeSeconds));
        smoothing = (float)(1.0 - std::exp(-1.0 / std::max(1.0, rate * fadeSeconds)));
        latency = input->getNodeProperties().latencyNumSamples;
        auto& rt = realtime();
        currentMode = previousMode = rt.mode.load(std::memory_order_relaxed);
        modeFade = 1.0f;
        gain = rt.gain.load(std::memory_order_relaxed);
        refWeight = rt.referenceOn.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        refGain = rt.referenceGain.load(std::memory_order_relaxed);
        meter.prepare(rate);
        rt.nodeSampleRate.store(rate, std::memory_order_relaxed);
    }

    void process(ProcessContext& pc) override {
        auto& rt = realtime();
        const auto src = input->getProcessedOutput();
        auto dest = pc.buffers.audio;
        pc.buffers.midi.copyFrom(src.midi);
        const auto frames = dest.getNumFrames();
        const auto srcChannels = src.audio.getNumChannels(), destChannels = dest.getNumChannels();
        if (destChannels == 0) return;

        const int targetMode = rt.mode.load(std::memory_order_relaxed);
        if (targetMode != currentMode) { previousMode = currentMode; currentMode = targetMode; modeFade = 0.0f; }
        const float targetGain = rt.gain.load(std::memory_order_relaxed);
        const float targetRefGain = rt.referenceGain.load(std::memory_order_relaxed);
        auto* reference = rt.reference.load(std::memory_order_acquire);
        const bool playing = playHead.isPlaying() && !playHead.isUserDragging();
        const bool usableReference = reference != nullptr && std::abs(reference->sampleRate - rate) < 0.5;
        const float targetRef = rt.referenceOn.load(std::memory_order_relaxed) && usableReference ? 1.0f : 0.0f;

        if (playing && !wasPlaying) rt.resetRequested.store(true, std::memory_order_relaxed);
        wasPlaying = playing;
        if (rt.resetRequested.exchange(false, std::memory_order_relaxed)) {
            rt.historyCount.store(0, std::memory_order_release);
            meter.prepare(rate);
        }

        // Timeline sample of each output frame, so the reference plays in time with what is heard.
        const auto split = playing && usableReference
            ? te::graph::referenceSampleRangeToSplitTimelineRange(playHead, pc.referenceSampleRange)
            : te::graph::SplitTimelineRange(juce::Range<int64_t>());
        const auto firstLength = (choc::buffer::FrameCount)split.timelineRange1.getLength();
        const int64 offsetFrames = (int64)std::llround(rt.referenceOffsetSeconds.load(std::memory_order_relaxed) * rate);

        auto sampleAt = [&](int channel, choc::buffer::FrameCount f) -> float {
            if (channel < (int)srcChannels) return src.audio.getSample((choc::buffer::ChannelCount)channel, f);
            return srcChannels == 1 ? src.audio.getSample(0, f) : 0.0f;
        };
        auto shape = [](int mode, float l, float r, float& outL, float& outR) {
            switch ((Mode)mode) {
                case Mode::mono: outL = outR = 0.5f * (l + r); break;
                case Mode::side: outL = outR = 0.5f * (l - r); break;
                case Mode::left: outL = outR = l; break;
                case Mode::right: outL = outR = r; break;
                case Mode::swap: outL = r; outR = l; break;
                default: outL = l; outR = r; break;
            }
        };
        int count = rt.historyCount.load(std::memory_order_relaxed);
        for (choc::buffer::FrameCount f = 0; f < frames; ++f) {
            float l = sampleAt(0, f), r = sampleAt(1, f);
            if (playing) {
                double block = 0;
                if (meter.add(l, r, block) && count < maxHistoryBlocks) {
                    rt.history[(size_t)count] = block;
                    rt.historyCount.store(++count, std::memory_order_release);
                }
            }
            if (refWeight < targetRef) refWeight = std::min(targetRef, refWeight + step);
            else if (refWeight > targetRef) refWeight = std::max(targetRef, refWeight - step);
            refGain += (targetRefGain - refGain) * smoothing;
            if (refWeight > 0.0f) {
                float rl = 0, rr = 0;
                if (playing && usableReference) {
                    const auto timeline = f < firstLength ? split.timelineRange1.getStart() + (int64)f
                                                          : split.timelineRange2.getStart() + (int64)(f - firstLength);
                    const auto index = timeline - (int64)latency - offsetFrames;
                    if (index >= 0 && index < reference->audio.getNumSamples()) {
                        rl = reference->audio.getSample(0, (int)index);
                        rr = reference->audio.getSample(1, (int)index);
                    }
                }
                l = l * (1.0f - refWeight) + rl * refWeight * refGain;
                r = r * (1.0f - refWeight) + rr * refWeight * refGain;
            }
            float outL, outR;
            shape(currentMode, l, r, outL, outR);
            if (modeFade < 1.0f) {
                float oldL, oldR;
                shape(previousMode, l, r, oldL, oldR);
                outL = oldL + (outL - oldL) * modeFade;
                outR = oldR + (outR - oldR) * modeFade;
                modeFade = std::min(1.0f, modeFade + step);
            }
            gain += (targetGain - gain) * smoothing;
            if (std::abs(targetGain - gain) < 1.0e-6f) gain = targetGain;
            if (destChannels == 1) { dest.getSample(0, f) = 0.5f * (outL + outR) * gain; continue; }
            dest.getSample(0, f) = outL * gain;
            dest.getSample(1, f) = outR * gain;
            for (choc::buffer::ChannelCount c = 2; c < destChannels; ++c) dest.getSample(c, f) = sampleAt((int)c, f) * gain;
        }
    }

private:
    std::unique_ptr<Node> input;
    te::graph::PlayHead& playHead;
    BlockMeter meter;
    double rate = 48000;
    int latency = 0, currentMode = 0, previousMode = 0;
    float step = 1.0f / 480.0f, smoothing = 1.0f / 480.0f, modeFade = 1.0f, gain = 1.0f, refWeight = 0.0f, refGain = 1.0f;
    bool wasPlaying = false;
};

double deviceRate(te::Engine& engine) {
    const auto rate = engine.getDeviceManager().getSampleRate();
    return rate > 0 ? rate : 48000.0;
}

std::unique_ptr<Reference> loadReference(te::Engine& engine, const File& file) {
    require(file.existsAsFile(), "Reference file not found");
    std::unique_ptr<AudioFormatReader> reader(engine.getAudioFileFormatManager().readFormatManager.createReaderFor(file));
    require(reader != nullptr, "Unsupported audio file");
    require(reader->sampleRate > 0 && reader->lengthInSamples > 0, "The reference file is empty");
    require(reader->lengthInSamples / reader->sampleRate <= maxReferenceSeconds, "Reference files are limited to 20 minutes");
    const int frames = (int)reader->lengthInSamples;
    AudioBuffer<float> source(2, frames);
    reader->read(&source, 0, frames, 0, true, true);
    if (reader->numChannels == 1) source.copyFrom(1, 0, source, 0, 0, frames);

    auto ref = std::make_unique<Reference>();
    ref->sourceRate = reader->sampleRate;
    ref->sampleRate = deviceRate(engine);
    ref->name = file.getFileName();
    ref->path = file.getFullPathName();
    if (std::abs(ref->sampleRate - reader->sampleRate) < 0.5) ref->audio = std::move(source);
    else {
        const double ratio = reader->sampleRate / ref->sampleRate;
        const int outFrames = (int)std::floor(frames / ratio);
        ref->audio.setSize(2, outFrames);
        // The interpolator's output lags its input by a fixed number of input samples; starting the input that
        // much later keeps the reference sample-aligned with the timeline (it only loses its first ~2 ms).
        const int skip = (int)WindowedSincInterpolator::getBaseLatency();
        for (int c = 0; c < 2; ++c) {
            WindowedSincInterpolator interpolator;
            interpolator.process(ratio, source.getReadPointer(c) + skip, ref->audio.getWritePointer(c), outFrames,
                                 std::max(0, frames - skip), 0);
        }
    }
    ref->lufs = integratedLoudness(ref->audio.getReadPointer(0), ref->audio.getReadPointer(1),
                                   ref->audio.getNumSamples(), ref->sampleRate);
    return ref;
}

void install(std::unique_ptr<Reference> next) {
    auto& c = controller();
    realtime().reference.store(next.get(), std::memory_order_release);
    c.retire(std::move(c.current));
    c.current = std::move(next);
    c.matchedGainDb = c.current && c.mixMeasured ? jlimit(-24.0, 24.0, c.mixLufs - c.current->lufs) : 0.0;
    c.publish();
}
}

double integratedLoudness(const float* left, const float* right, int frames, double sampleRate) {
    BlockMeter meter;
    meter.prepare(sampleRate);
    std::vector<double> blocks;
    double block = 0;
    for (int i = 0; i < frames; ++i)
        if (meter.add(left[i], right[i], block)) blocks.push_back(block);
    return gatedLoudness(blocks);
}

std::unique_ptr<te::graph::Node> wrapMonitorSection(te::Edit&, const te::CreateNodeParams& params,
                                                    std::unique_ptr<te::graph::Node> node) {
    if (!node) return node;
    return std::make_unique<MonitorNode>(std::move(node), params.processState.playHeadState.playHead);
}

var monitorState(te::Engine& engine) {
    auto& c = controller();
    c.updateLoudness();
    var reference;
    if (c.current) {
        const bool mismatch = std::abs(c.current->sampleRate - deviceRate(engine)) >= 0.5;
        reference = object({{"name", c.current->name}, {"path", c.current->path},
            {"durationSeconds", c.current->audio.getNumSamples() / c.current->sampleRate},
            {"lufs", c.current->lufs}, {"sampleRate", c.current->sampleRate}, {"sampleRateMismatch", mismatch}});
    }
    return object({{"mode", c.mode}, {"levelDb", c.levelDb}, {"dim", c.dim}, {"dimDb", c.dimDb}, {"cut", c.cut},
        {"referenceOn", c.referenceOn && c.current != nullptr}, {"referenceMatch", c.match},
        {"referenceOffsetSeconds", c.offsetSeconds}, {"reference", reference},
        {"mixLufs", c.mixMeasured ? var(c.mixLufs) : var()},
        {"referenceGainDb", c.current && c.match ? var(c.matchedGainDb) : var(0.0)}});
}

var monitorSet(te::Engine& engine, const var& p) {
    require(p.isObject(), "params must be an object");
    auto& c = controller();
    // Validate everything before changing anything.
    String mode = c.mode;
    if (p.hasProperty("mode")) {
        mode = stringField(p, "mode");
        require(modeNames.contains(mode), "mode must be stereo, mono, side, left, right or swap");
    }
    const double level = p.hasProperty("levelDb") ? numberField(p, "levelDb", -60, 12) : c.levelDb;
    const double dimDb = p.hasProperty("dimDb") ? numberField(p, "dimDb", -40, 0) : c.dimDb;
    const bool dim = p.hasProperty("dim") ? boolField(p, "dim") : c.dim;
    const bool cut = p.hasProperty("cut") ? boolField(p, "cut") : c.cut;
    const bool referenceOn = p.hasProperty("referenceOn") ? boolField(p, "referenceOn") : c.referenceOn;
    require(!referenceOn || c.current != nullptr, "Load a reference file first");
    const bool match = p.hasProperty("referenceMatch") ? boolField(p, "referenceMatch") : c.match;
    const double offset = p.hasProperty("referenceOffsetSeconds") ? numberField(p, "referenceOffsetSeconds", -600, 600) : c.offsetSeconds;
    c.mode = mode; c.levelDb = level; c.dimDb = dimDb; c.dim = dim; c.cut = cut;
    c.referenceOn = referenceOn; c.match = match; c.offsetSeconds = offset;
    // A device sample rate change since loading: resample the reference again from its file.
    if (c.current && std::abs(c.current->sampleRate - deviceRate(engine)) >= 0.5 && File(c.current->path).existsAsFile())
        install(loadReference(engine, File(c.current->path)));
    c.publish();
    return monitorState(engine);
}

var monitorReferenceLoad(te::Engine& engine, const File& file) {
    install(loadReference(engine, file));
    return monitorState(engine);
}

var monitorReferenceClear(te::Engine& engine) {
    auto& c = controller();
    c.referenceOn = false;
    install({});
    return monitorState(engine);
}
}

namespace afm {
bool withMonitorReference(te::Engine&, const std::function<void(const AudioBuffer<float>&, double, const String&)>& use) {
    auto& c = controller();
    if (!c.current) return false;
    use(c.current->audio, c.current->sampleRate, c.current->name);
    return true;
}

void withReferenceFile(te::Engine& engine, const File& file, const std::function<void(const AudioBuffer<float>&, double, const String&)>& use) {
    auto reference = loadReference(engine, file);
    use(reference->audio, reference->sampleRate, reference->name);
}

var Session::executeMonitor(const String& method, const var& p) {
    // Channel listen (AFL / PFL) belongs to the open project's tracks; the rest of the monitor to the engine.
    auto withListen = [this](var state) {
        const auto listen = channelListenState(*edit);
        state.getDynamicObject()->setProperty("listenMode", listen["listenMode"]);
        state.getDynamicObject()->setProperty("listening", listen["listening"]);
        return state;
    };
    if (method == "monitor.get") return withListen(monitorState(engine));
    if (method == "monitor.set") {
        if (p.hasProperty("listenMode")) channelListenSet(*edit, object({{"listenMode", p["listenMode"]}}));
        return withListen(monitorSet(engine, p));
    }
    if (method == "monitor.listen") {
        require(p.hasProperty("trackId") || (p.hasProperty("clear") && boolField(p, "clear")), "Choose a track to listen to, or clear");
        if (p.hasProperty("trackId")) require(p.hasProperty("enabled"), "enabled is required");
        channelListenSet(*edit, p);
        return withListen(monitorState(engine));
    }
    if (method == "monitor.reference_load") {
        const auto path = stringField(p, "path");
        require(juce::File::isAbsolutePath(path), "path must be an absolute audio file path");
        return monitorReferenceLoad(engine, juce::File(path));
    }
    if (method == "monitor.reference_clear") return monitorReferenceClear(engine);
    throw std::runtime_error("Unknown monitor command: " + method.toStdString());
}
}
