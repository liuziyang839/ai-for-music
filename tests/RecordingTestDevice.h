#pragma once
#include "../src/Session.h"
#include <array>
#include <atomic>

namespace afm {
// Opt-in test driver for --headless --test-inputs. It opens no hardware and
// feeds actual Tracktion input devices, not a mock of the command layer.
class RecordingTestDevice final : private juce::HighResolutionTimer, private juce::Timer {
public:
    explicit RecordingTestDevice(Session&);
    ~RecordingTestDevice() override;
private:
    void hiResTimerCallback() override;
    void timerCallback() override;
    Session& session;
    te::HostedAudioDeviceInterface& device;
    juce::AudioBuffer<float> buffer{2, 480};
    juce::MidiBuffer midi;
    std::atomic<float> peak{0};
    std::atomic<juce::int64> frames{0};
    struct Pulse { juce::int64 frame; float peak; };
    std::array<Pulse, 64> pulses;
    juce::AbstractFifo pulseQueue{(int)pulses.size()};
    juce::Array<juce::var> recentPulses;
    juce::int64 pulseStart = -1;
    float pulsePeak = 0;
};
}
