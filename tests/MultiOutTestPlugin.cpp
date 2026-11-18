#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cmath>
#include <cstdlib>
#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace {
class MultiOutTestPlugin final : public juce::AudioProcessor {
public:
    MultiOutTestPlugin()
        : AudioProcessor(BusesProperties()
            .withOutput("Main", juce::AudioChannelSet::stereo(), true)
            .withOutput("Stereo Aux", juce::AudioChannelSet::stereo(), false)
            .withOutput("Mono Aux", juce::AudioChannelSet::mono(), false)) {
        addParameter(level);
        addParameter(impulseMode);
        addParameter(fault);
        addParameter(trigger);
    }

    const juce::String getName() const override { return "AFM Multi Out Test"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor(*this); }
    void releaseResources() override {}

    bool isBusesLayoutSupported(const BusesLayout& layout) const override {
        const auto stereo = juce::AudioChannelSet::stereo();
        const auto mono = juce::AudioChannelSet::mono();
        return layout.outputBuses.size() == 3 && layout.getMainOutputChannelSet() == stereo
            && (layout.outputBuses[1].isDisabled() || layout.outputBuses[1] == stereo)
            && (layout.outputBuses[2].isDisabled() || layout.outputBuses[2] == mono);
    }

    void prepareToPlay(double rate, int) override {
        sampleRate = rate;
        notes.fill(-1);
        phase.fill(0);
        articulation = noteArticulation = 0;
        pendingImpulse.fill(false);
    }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override {
        buffer.clear();
        int start = 0;
        bool playingNote = false;
        for (const auto message : midi) {
            const auto event = message.getMessage();
            const int end = juce::jlimit(start, buffer.getNumSamples(), message.samplePosition);
            render(buffer, start, end);
            const int bus = event.getChannel() - 1;
            // These two fixture keys latch the pitch of the main bus. A pulse
            // can select the tone without sounding an extra test note.
            if (bus == 0 && (event.isNoteOn() || event.isNoteOff()) &&
                (event.getNoteNumber() == 1 || event.getNoteNumber() == 2)) {
                if (event.isNoteOn()) articulation = event.getNoteNumber() - 1;
                start = end;
                continue;
            }
            if (bus >= 0 && bus < (int)notes.size()) {
                if (event.isNoteOn()) {
                    playingNote = true;
                    notes[bus] = event.getNoteNumber();
                    phase[bus] = 0;
                    pendingImpulse[bus] = true;
                    if (bus == 0) noteArticulation = articulation;
                } else if (event.isAllNotesOff() || event.isAllSoundOff() ||
                    (event.isNoteOff() && notes[bus] == event.getNoteNumber())) notes[bus] = -1;
            }
            start = end;
        }
        render(buffer, start, buffer.getNumSamples());
        midi.clear();
        if (playingNote && trigger->get()) {
            if (fault->getIndex() == 1) {
               #if JUCE_WINDOWS
                RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
               #else
                std::abort();
               #endif
            } else if (fault->getIndex() == 2) {
                for (;;) juce::Thread::sleep(250);
            }
        }
    }

    void getStateInformation(juce::MemoryBlock& state) override {
        juce::MemoryOutputStream output(state, false);
        output.writeFloat(level->get());
        output.writeInt(impulseMode->get() ? 1 : 0);
    }
    void setStateInformation(const void* data, int size) override {
        if (size == 4 || size == 8) {
            juce::MemoryInputStream input(data, (size_t)size, false);
            level->setValueNotifyingHost(input.readFloat());
            impulseMode->setValueNotifyingHost(size == 8 && input.readInt() != 0 ? 1.0f : 0.0f);
            fault->setValueNotifyingHost(0);
            trigger->setValueNotifyingHost(0);
        }
    }

private:
    void render(juce::AudioBuffer<float>& buffer, int start, int end) {
        static constexpr std::array frequencies{220.0, 330.0, 440.0};
        for (int bus = 0; bus < (int)notes.size(); ++bus) {
            if (notes[bus] < 0) continue;
            auto output = getBusBuffer(buffer, false, bus);
            if (output.getNumChannels() == 0) continue;
            const auto frequency = frequencies[bus] + (bus == 0 ? 55.0 * noteArticulation : 0.0);
            const auto step = juce::MathConstants<double>::twoPi * frequency / sampleRate;
            const auto gain = level->get();
            for (int frame = start; frame < end; ++frame) {
                const auto sample = impulseMode->get() ? (pendingImpulse[bus] ? gain : 0.0f) : (float)std::sin(phase[bus]) * gain;
                pendingImpulse[bus] = false;
                phase[bus] += step;
                output.setSample(0, frame, sample);
                if (output.getNumChannels() == 2) output.setSample(1, frame, sample * 0.5f);
            }
        }
    }

    juce::AudioParameterFloat* level = new juce::AudioParameterFloat({"level", 1}, "Tone Level", {0.0f, 1.0f}, 0.24f);
    juce::AudioParameterBool* impulseMode = new juce::AudioParameterBool({"impulse_mode", 1}, "Impulse Mode", false);
    juce::AudioParameterChoice* fault = new juce::AudioParameterChoice({"fault", 1}, "Fault",
        {"None", "Access violation", "Infinite loop"}, 0);
    juce::AudioParameterBool* trigger = new juce::AudioParameterBool({"trigger", 1}, "Trigger", false);
    std::array<bool, 3> pendingImpulse{};
    double sampleRate = 48000;
    int articulation = 0, noteArticulation = 0;
    std::array<int, 3> notes{-1, -1, -1};
    std::array<double, 3> phase{};
};
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MultiOutTestPlugin(); }
