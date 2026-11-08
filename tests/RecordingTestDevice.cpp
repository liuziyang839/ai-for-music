#include "RecordingTestDevice.h"
#include <cmath>

namespace afm {
RecordingTestDevice::RecordingTestDevice(Session& owner)
    : session(owner), device(session.engine.getDeviceManager().getHostedAudioDeviceInterface()) {
    te::HostedAudioDeviceInterface::Parameters parameters;
    parameters.sampleRate = 48000; parameters.blockSize = 480;
    parameters.inputNames = {"Test sine", "Test silence"};
    parameters.useMidiDevices = false;
    device.initialise(parameters);
    device.prepareToPlay(48000, 480);
    // Hosted-only initialise disables the hardware scan timer, including its
    // initial pending MIDI scan. Explicitly request the first hosted MIDI scan.
    session.engine.getDeviceManager().rescanMidiDeviceList();
    session.edit->getTransport().ensureContextAllocated();
    juce::HighResolutionTimer::startTimer(10);
    juce::Timer::startTimer(100);
}
RecordingTestDevice::~RecordingTestDevice() {
    juce::HighResolutionTimer::stopTimer();
    juce::Timer::stopTimer();
}
void RecordingTestDevice::hiResTimerCallback() {
    auto start = frames.load();
    midi.clear();
    for (int i = 0; i < buffer.getNumSamples(); ++i) {
        auto frame = start + i;
        buffer.setSample(0, i, 0.125f * (float)std::sin(frame * juce::MathConstants<double>::twoPi * 220.0 / 48000.0));
        buffer.setSample(1, i, 0);
        if (frame % 24000 == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), i);
        if (frame % 24000 == 12000) midi.addEvent(juce::MidiMessage::noteOff(1, 69), i);
    }
    device.processBlock(buffer, midi);
    const std::array magnitudes{buffer.getMagnitude(0, 0, buffer.getNumSamples()), buffer.getMagnitude(1, 0, buffer.getNumSamples())};
    const auto measured = std::max(magnitudes[0], magnitudes[1]);
    auto old = peak.load();
    while (measured > old && !peak.compare_exchange_weak(old, measured)) {}
    // Track the onset and level of each short output pulse for click tests.
    if (measured > 0.005f) {
        if (currentPulse.frame < 0) currentPulse.frame = start;
        currentPulse.peak = std::max(currentPulse.peak, measured);
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
            auto& first = currentPulse.channelFrames[(size_t)channel];
            const auto magnitude = magnitudes[(size_t)channel];
            currentPulse.channelPeaks[(size_t)channel] = std::max(currentPulse.channelPeaks[(size_t)channel], magnitude);
            if (first < 0 && magnitude > 0.005f) {
                const auto* samples = buffer.getReadPointer(channel);
                const auto* end = samples + buffer.getNumSamples();
                first = start + (std::find_if(samples, end, [](float sample) { return std::abs(sample) > 0.005f; }) - samples);
            }
        }
    } else if (currentPulse.frame >= 0) {
        pulseQueue.write(1).forEach([&](int index) { pulses[(size_t)index] = currentPulse; });
        currentPulse = {};
    }
    frames += buffer.getNumSamples();
}
void RecordingTestDevice::timerCallback() {
    juce::Array<juce::var> routes;
    for (auto* input : session.edit->getAllInputDevices()) for (auto id : input->getTargets()) {
        auto* track = te::findAudioTrackForID(*session.edit, id);
        routes.add(object({{"inputId", input->getInputDevice().getDeviceID()}, {"trackId", id.toString()},
            {"recordEnabled", input->isRecordingEnabled(id)}, {"live", track && input->isLivePlayEnabled(*track)}}));
    }
    pulseQueue.read(pulseQueue.getNumReady()).forEach([&](int index) {
        const auto pulse = pulses[(size_t)index];
        if (recentPulses.size() >= (int)pulses.size()) recentPulses.remove(0);
        recentPulses.add(object({{"frame", pulse.frame}, {"peak", pulse.peak},
            {"leftFrame", pulse.channelFrames[0]}, {"rightFrame", pulse.channelFrames[1]},
            {"leftPeak", pulse.channelPeaks[0]}, {"rightPeak", pulse.channelPeaks[1]}}));
    });
    auto data = object({{"frames", frames.load()}, {"peak", peak.exchange(0)}, {"routes", routes}, {"pulses", recentPulses}});
    juce::TemporaryFile file(session.root.getChildFile(".runtime/test-inputs.json"));
    if (file.getFile().replaceWithText(juce::JSON::toString(data))) file.overwriteTargetFileWithTemporary();
}
}
