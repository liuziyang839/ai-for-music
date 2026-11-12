#include "RealtimeLatencyProbe.h"
#include <cmath>

namespace afm {
std::atomic<RealtimeLatencyProbe*> RealtimeLatencyProbe::active{nullptr};
thread_local juce::int64 RealtimeLatencyProbe::midiIngressTicks = 0;

RealtimeLatencyProbe::RealtimeLatencyProbe(te::AutomatableParameter& p, bool isVca, double rate, int block)
    : owner(p.getPlugin()), parameter(&p), vca(isVca), sampleRate(rate), blockSize(block) {
    require(active.load() == nullptr, "A latency observation is already active");
    active.store(this);
    // VCA controllers carry no audio. Only their member gain processors may
    // acknowledge application; observing a controller's own fader is premature.
    if (!vca) te::VolumeAndPanPlugin::liveGainObserver.store(&observeGain);
}
RealtimeLatencyProbe::~RealtimeLatencyProbe() {
    // Session/test-device teardown stops audio and MIDI input before destruction.
    te::VolumeAndPanPlugin::liveGainObserver.store(nullptr);
    active.store(nullptr);
}
void RealtimeLatencyProbe::beginDeviceBlock(juce::int64 frame) noexcept {
    if (auto* probe = active.load()) probe->deviceFrame.store(frame);
}
te::AutomatableParameter* RealtimeLatencyProbe::watchedParameter() noexcept {
    auto* probe = active.load();
    return probe ? probe->parameter.get() : nullptr;
}
void RealtimeLatencyProbe::publish(te::AutomatableParameter& p, float nativeValue, double value,
                                 juce::int64 ingress, bool midi) noexcept {
    auto* probe = active.load();
    if (!probe || probe->parameter.get() != &p) return;
    const int index = probe->count.fetch_add(1);
    if (index >= capacity) return;
    auto& row = probe->updates[(size_t)index];
    row.native = nativeValue; row.value = value; row.ingress = ingress; row.midi = midi;
    row.status.store(pending, std::memory_order_release);
}
void RealtimeLatencyProbe::observeGain(te::AutomatableParameter& p, float consumedValue,
                                  const te::PluginRenderContext& context) noexcept {
    auto* probe = active.load();
    if (!probe || probe->parameter.get() != &p || context.bufferNumSamples <= 0) return;
    const auto ticks = juce::Time::getHighResolutionTicks();
    const auto frame = probe->deviceFrame.load();
    if (frame < 0) return;
    const int size = std::min(capacity, probe->count.load());
    juce::int64 latest = 0;
    for (int index = 0; index < size; ++index) {
        auto& row = probe->updates[(size_t)index];
        if (row.status.load(std::memory_order_acquire) != pending || row.ingress > ticks
            || row.native != consumedValue) continue;
        int expected = pending;
        if (!row.status.compare_exchange_strong(expected, applying, std::memory_order_acq_rel)) continue;
        row.consumed = ticks; row.frame = frame;
        row.offset = context.bufferStartSample; row.samples = context.bufferNumSamples;
        row.editSeconds = context.editTime.getStart().inSeconds();
        latest = std::max(latest, row.ingress);
        row.status.store(applied, std::memory_order_release);
    }
    // A mailbox can coalesce an update before audio sees it. Retain that fact;
    // never fabricate a successful observation or silently discard the sample.
    if (latest) for (int index = 0; index < size; ++index) {
        auto& row = probe->updates[(size_t)index];
        if (row.status.load(std::memory_order_acquire) == pending && row.ingress < latest) {
            int expected = pending;
            if (!row.status.compare_exchange_strong(expected, applying, std::memory_order_acq_rel)) continue;
            row.consumed = ticks; row.frame = frame;
            row.status.store(superseded, std::memory_order_release);
        }
    }
}
var RealtimeLatencyProbe::snapshot() const {
    juce::Array<var> rows;
    const int total = count.load();
    const auto frequency = juce::Time::getHighResolutionTicksPerSecond();
    for (int index = 0; index < std::min(total, capacity); ++index) {
        const auto& row = updates[(size_t)index];
        const int state = row.status.load(std::memory_order_acquire);
        if (state == publishing) {
            rows.add(object({{"sequence", index + 1}, {"status", "publishing"}}));
            continue;
        }
        auto record = object({{"sequence", index + 1}, {"source", row.midi ? "midi" : vca ? "vca" : "fader"},
            {"value", row.value}, {"nativeValue", row.native}, {"ingressTicks", row.ingress},
            {"status", state == applied ? "applied" : state == superseded ? "superseded" : state == applying ? "applying" : "pending"}});
        // The callback owns result fields until its release-store of a terminal
        // state. Pending snapshots must not read those concurrently written fields.
        if (state == applied || state == superseded) {
            auto* fields = record.getDynamicObject();
            fields->setProperty("appliedTicks", row.consumed);
            fields->setProperty("deviceBlockFrame", row.frame);
            if (state == applied) {
                fields->setProperty("sampleOffset", row.offset);
                fields->setProperty("renderSamples", row.samples);
                fields->setProperty("editTimeSeconds", row.editSeconds);
                fields->setProperty("latencyMs", (row.consumed - row.ingress) * 1000.0 / frequency);
            }
        }
        rows.add(record);
    }
    return object({{"clock", "juce::Time::getHighResolutionTicks"}, {"ticksPerSecond", frequency},
        {"targetKind", vca ? "vca" : "fader"}, {"sampleRate", sampleRate}, {"blockSizeSamples", blockSize},
        {"capacity", capacity}, {"dropped", std::max(0, total - capacity)}, {"updates", rows}});
}
}
