#pragma once
#include "Session.h"
#include <atomic>
#include <cmath>

namespace afm {
inline bool isVirtualAudioOutput(const String& name) {
    for (const auto* hint : {"virtual", "UU", "VB-Audio", "CABLE", "Voicemeeter", "remote", "Hosted Device"})
        if (name.containsIgnoreCase(hint)) return true;
    return name.contains(String::fromUTF8("虚拟"));
}

// Only queried by the explicit audio commands, never by the frequently pushed snapshot.
inline String systemDefaultAudioOutput(juce::AudioDeviceManager& manager) {
#if JUCE_WINDOWS
    for (auto* type : manager.getAvailableDeviceTypes()) {
        if (type->getTypeName() != "Windows Audio") continue; // WASAPI shared, including the OS default
        type->scanForDevices();
        return type->getDeviceNames(false)[type->getDefaultDeviceIndex(false)];
    }
#endif
    return {};
}

inline var currentAudioDevice(juce::AudioDeviceManager& manager) {
    const auto setup = manager.getAudioDeviceSetup();
    auto* device = manager.getCurrentAudioDevice();
    juce::Array<var> rates, sizes, outputChannels;
    if (device) {
        for (auto value : device->getAvailableSampleRates()) rates.add(value);
        for (auto value : device->getAvailableBufferSizes()) sizes.add(value);
        if (device->isOpen())
            for (const auto& name : device->getOutputChannelNames()) outputChannels.add(name);
    }
    const double rate = device ? device->getCurrentSampleRate() : 0.0;
    return object({{"type", manager.getCurrentAudioDeviceType()}, {"output", setup.outputDeviceName},
        {"input", setup.inputDeviceName}, {"sampleRate", rate},
        {"bufferSize", device ? device->getCurrentBufferSizeSamples() : 0},
        {"availableSampleRates", rates}, {"availableBufferSizes", sizes},
        {"outputChannelNames", outputChannels},
        {"outputLatencyMs", rate > 0 ? 1000.0 * device->getOutputLatencyInSamples() / rate : 0.0},
        {"inputLatencyMs", rate > 0 ? 1000.0 * device->getInputLatencyInSamples() / rate : 0.0},
        {"systemDefaultOutput", systemDefaultAudioOutput(manager)},
        {"isVirtual", isVirtualAudioOutput(setup.outputDeviceName)}});
}

inline std::unique_ptr<juce::XmlElement> audioSetupXml(juce::AudioDeviceManager& manager) {
    auto xml = manager.createStateXml();
    if (!xml) xml = std::make_unique<juce::XmlElement>("DEVICESETUP");
    const auto setup = manager.getAudioDeviceSetup();
    xml->setAttribute("deviceType", manager.getCurrentAudioDeviceType());
    xml->removeAttribute("audioDeviceName");
    xml->setAttribute("audioOutputDeviceName", setup.outputDeviceName);
    xml->setAttribute("audioInputDeviceName", setup.inputDeviceName);
    xml->setAttribute("audioDeviceRate", setup.sampleRate);
    xml->setAttribute("audioDeviceBufferSize", setup.bufferSize);
    xml->setAttribute("audioDeviceInChans", setup.inputChannels.toString(2));
    xml->setAttribute("audioDeviceOutChans", setup.outputChannels.toString(2));
    if (setup.useDefaultInputChannels) xml->removeAttribute("audioDeviceInChans");
    if (setup.useDefaultOutputChannels) xml->removeAttribute("audioDeviceOutChans");
    return xml;
}

// JUCE mixes this callback with Tracktion's callback. It has no Edit/transport dependency.
class AudioTestTone final : private juce::AudioIODeviceCallback, private juce::Timer {
public:
    AudioTestTone(juce::AudioDeviceManager& m, double seconds, double hz)
        : manager(m), duration(seconds), frequency(hz) {
        manager.addAudioCallback(this);
        attached = true;
        startTimer(20);
    }
    ~AudioTestTone() override { stop(); }
private:
    void stop() {
        stopTimer();
        if (attached) { manager.removeAudioCallback(this); attached = false; }
    }
    void timerCallback() override { if (finished.load()) stop(); }
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override {
        if (started) { finished.store(true); return; }
        started = true;
        rate = device->getCurrentSampleRate();
        total = (juce::int64)std::llround(rate * duration);
        fade = juce::jmax(1.0, rate * 0.02);
        frame = 0;
        finished.store(false);
    }
    void audioDeviceStopped() override { finished.store(true); }
    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* output, int channels,
                                         int samples, const juce::AudioIODeviceCallbackContext&) override {
        for (int c = 0; c < channels; ++c)
            if (output[c]) juce::FloatVectorOperations::clear(output[c], samples);
        if (finished.load()) return;
        constexpr double amplitude = 0.12589254117941673; // -18 dBFS peak
        for (int i = 0; i < samples && frame < total; ++i, ++frame) {
            const auto envelope = juce::jmin(1.0, (double)frame / fade, (double)(total - 1 - frame) / fade);
            const float value = (float)(amplitude * envelope
                * std::sin(juce::MathConstants<double>::twoPi * frequency * (double)frame / rate));
            for (int c = 0; c < channels; ++c) if (output[c]) output[c][i] = value;
        }
        if (frame >= total) finished.store(true);
    }
    juce::AudioDeviceManager& manager;
    double duration, frequency, rate = 0, fade = 1;
    juce::int64 frame = 0, total = 0;
    std::atomic<bool> finished{false};
    bool started = false;
    bool attached = false;
};
}
