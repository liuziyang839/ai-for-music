#pragma once
#include "Session.h"
#include <array>
#include <atomic>

namespace afm {
// Private --test-midi diagnostics. No allocation, lock, IPC or file I/O in
// publish/observe. Immutable slots are never reused while a host is running.
class RealtimeLatencyProbe final {
public:
    explicit RealtimeLatencyProbe(te::AutomatableParameter&);
    ~RealtimeLatencyProbe();
    static thread_local juce::int64 midiIngressTicks;
    static bool enabled() noexcept { return active.load() != nullptr; }
    static void publish(te::AutomatableParameter&, float nativeValue, double value,
                        juce::int64 ingressTicks, bool midi) noexcept;
    static void beginDeviceBlock(juce::int64 frame) noexcept;
    var snapshot() const;
private:
    enum { publishing, pending, applied, superseded };
    struct Update {
        std::atomic<int> status{publishing};
        juce::int64 ingress = 0, consumed = 0, frame = -1;
        double value = 0, editSeconds = 0;
        float native = 0;
        int offset = 0, samples = 0;
        bool midi = false;
    };
    static constexpr int capacity = 4096;
    std::array<Update, capacity> updates;
    std::atomic<int> count{0};
    std::atomic<juce::int64> deviceFrame{-1};
    te::Plugin::Ptr owner;
    te::AutomatableParameter::Ptr parameter;
    static std::atomic<RealtimeLatencyProbe*> active;
    static void observe(te::AutomatableParameter&, float, const te::PluginRenderContext&) noexcept;
};
}
