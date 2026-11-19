#pragma once
#include "../src/Session.h"
#include <array>
#include <atomic>
#include <fstream>

namespace afm {
// Opt-in test driver for --headless --test-inputs. It opens no hardware and
// feeds actual Tracktion input devices, not a mock of the command layer.
class RecordingTestDevice final : private juce::HighResolutionTimer, private juce::Timer, private juce::Thread {
public:
    explicit RecordingTestDevice(Session&);
    ~RecordingTestDevice() override;
private:
    void hiResTimerCallback() override;
    void timerCallback() override;
    void run() override;
    Session& session;
    te::HostedAudioDeviceInterface& device;
    const juce::File metricsFile, triggerFile, routeFile;
    juce::CriticalSection publicationLock;
    juce::var pendingMetrics;
    juce::String pendingTrigger, pendingRoute;
    juce::AudioBuffer<float> buffer{2, 480};
    juce::MidiBuffer midi;
    struct TimedMidi { juce::int64 frame; juce::MidiMessage message; };
    bool scriptedMidi = false, wasScriptActive = false;
    enum class ScriptClock { recording, playing, manual };
    ScriptClock scriptClock = ScriptClock::recording;
    double scriptStartBeat = 0;
    juce::String trigger;
    std::vector<TimedMidi> midiScript;
    std::atomic<juce::int64> midiOrigin{-1};
    std::atomic<float> peak{0};
    std::atomic<juce::int64> frames{0};
    std::atomic<unsigned> clockSequence{0};
    std::atomic<juce::int64> clockFrame{0}, clockTicks{0};
    struct Pulse {
        juce::int64 frame = -1;
        float peak = 0;
        std::array<juce::int64, 2> channelFrames{-1, -1};
        std::array<float, 2> channelPeaks{};
    };
    std::array<Pulse, 64> pulses;
    juce::AbstractFifo pulseQueue{(int)pulses.size()};
    juce::Array<juce::var> recentPulses;
    Pulse currentPulse;
    const bool captureOutput;
    const bool pairedInputs;
    // Optional sample-exact PDC instrumentation. The audio callback only copies
    // into this bounded SPSC queue. Its sole consumer and all filesystem work
    // run on the writer thread, independently of message-thread responsiveness.
    struct AudioBlock {
        juce::int64 frame = 0, timelineSample = 0;
        int latency = 0, playing = 0;
        std::array<float, 960> samples{};
        double processingMicros = 0;
    };
    struct MultiAudioBlock {
        juce::int64 frame = 0, timelineSample = 0;
        int latency = 0, playing = 0, channels = 0, reserved = 0;
        std::array<float, 480 * 16> samples{};
    };
    std::vector<AudioBlock> audioBlocks;
    std::vector<MultiAudioBlock> multiAudioBlocks;
    juce::AbstractFifo audioQueue{1024};
    std::unique_ptr<std::ofstream> audioCapture, multiAudioCapture, timingCapture;
    int configuredOutputChannels = 2;
    std::atomic<int> captureOverflows{0};
    std::atomic<int> callbackOverruns{0};
    std::atomic<double> maxProcessingMicros{0};
    std::atomic<double> totalProcessingMicros{0};
    std::atomic<juce::int64> processingCallbacks{0};
    juce::int64 capturedFrames = 0;
    bool loopbackAudio = false;
    int inputLatency = 0, outputLatency = 0;
    struct OutputEvent { juce::int64 frame; int size, status, number, value; };
    std::array<OutputEvent, 512> outputEvents;
    juce::AbstractFifo outputQueue{(int)outputEvents.size()};
    juce::Array<juce::var> recentOutput;
};
}
