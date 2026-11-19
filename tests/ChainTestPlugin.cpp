#include <juce_audio_processors/juce_audio_processors.h>

namespace {
class ChainTestPlugin final : public juce::AudioProcessor {
public:
    ChainTestPlugin() : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {}
    const juce::String getName() const override { return "AFM Chain Test"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}
    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override {
        audio.applyGain(0.75f);
    }
};
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ChainTestPlugin(); }
