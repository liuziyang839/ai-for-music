#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace {
class SampleEditorTestPlugin final : public juce::AudioProcessor {
public:
    SampleEditorTestPlugin() : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
        auto parameter = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("gain", 1), "Gain", 0.f, 2.f, .75f);
        gain = parameter.get();
        addParameter(parameter.release());
    }

    const juce::String getName() const override { return "AFM Sample Editor Test"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return echoFrames / sampleRate; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }

    bool isBusesLayoutSupported(const BusesLayout& layout) const override {
        return layout.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
            && layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }

    void prepareToPlay(double rate, int) override {
        sampleRate = rate;
        cursor = 0;
        ring = {};
        setLatencySamples(latency);
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override {
        if (fault == 1) {
            for (int c = 0; c < audio.getNumChannels(); ++c)
                std::fill_n(audio.getWritePointer(c), audio.getNumSamples(), std::numeric_limits<float>::quiet_NaN());
            return;
        }
        if (fault == 2) {
           #if JUCE_WINDOWS
            RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
           #else
            std::abort();
           #endif
        }
        if (fault == 3) juce::Thread::sleep(45000);
        const auto level = gain->get();
        for (int i = 0; i < audio.getNumSamples(); ++i) {
            for (int c = 0; c < 2; ++c) {
                auto& memory = ring[(size_t)c];
                memory[(size_t)cursor] = audio.getSample(c, i);
                const auto direct = memory[(size_t)((cursor + capacity - latency) % capacity)];
                const auto echo = memory[(size_t)((cursor + capacity - latency - echoFrames) % capacity)];
                audio.setSample(c, i, level * direct + .25f * echo);
            }
            cursor = (cursor + 1) % capacity;
        }
    }

    void getStateInformation(juce::MemoryBlock& output) override {
        juce::MemoryOutputStream state(output, false);
        state.write("AFMSFX01", 8);
        state.writeFloat(gain->get());
        state.writeInt(fault);
    }

    void setStateInformation(const void* bytes, int size) override {
        if (!bytes || size != 16 || std::memcmp(bytes, "AFMSFX01", 8))
            throw std::runtime_error("Sample fixture rejected state");
        juce::MemoryInputStream state(bytes, (size_t)size, false);
        state.skipNextBytes(8);
        const auto value = state.readFloat();
        const auto nextFault = state.readInt();
        if (!std::isfinite(value) || value < 0 || value > 2 || nextFault < 0 || nextFault > 3)
            throw std::runtime_error("Sample fixture rejected state values");
        *gain = value;
        fault = nextFault;
    }

private:
    static constexpr int latency = 37, echoFrames = 64, capacity = latency + echoFrames + 1;
    std::array<std::array<float, capacity>, 2> ring{};
    double sampleRate = 48000;
    juce::AudioParameterFloat* gain = nullptr;
    int cursor = 0, fault = 0;
};
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SampleEditorTestPlugin; }
