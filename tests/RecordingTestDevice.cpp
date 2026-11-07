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
    auto measured = std::max(buffer.getMagnitude(0, 0, buffer.getNumSamples()), buffer.getMagnitude(1, 0, buffer.getNumSamples()));
    auto old = peak.load();
    while (measured > old && !peak.compare_exchange_weak(old, measured)) {}
    // Track the onset and level of each short output pulse for click tests.
    if (measured > 0.005f) {
        if (pulseStart < 0) pulseStart = start;
        pulsePeak = std::max(pulsePeak, measured);
    } else if (pulseStart >= 0) {
        pulseQueue.write(1).forEach([&](int index) { pulses[(size_t)index] = {pulseStart, pulsePeak}; });
        pulseStart = -1;
        pulsePeak = 0;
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
        recentPulses.add(object({{"frame", pulse.frame}, {"peak", pulse.peak}}));
    });
    auto data = object({{"frames", frames.load()}, {"peak", peak.exchange(0)}, {"routes", routes}, {"pulses", recentPulses}});
    juce::TemporaryFile file(session.root.getChildFile(".runtime/test-inputs.json"));
    if (file.getFile().replaceWithText(juce::JSON::toString(data))) file.overwriteTargetFileWithTemporary();
}
}
