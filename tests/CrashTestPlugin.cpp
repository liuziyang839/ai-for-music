#include <juce_audio_processors/juce_audio_processors.h>
#include "tracktion_RetimingDelay.h"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>
#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace {
// A plugin-origin observation, not an automatable host control. publish() is
// called only by the native processor when Probe is enabled. Its setter ignores
// host writes; notifications carry actual observations across the VST3 boundary.
class ObservationParameter final : public juce::AudioProcessorParameterWithID {
public:
    ObservationParameter(const char* id, const char* name, double scale)
        : AudioProcessorParameterWithID({id, 1}, name,
            juce::AudioProcessorParameterWithIDAttributes().withMeta(true).withAutomatable(false)), divisor(scale) {}
    float getValue() const override { return value.load(std::memory_order_relaxed); }
    void setValue(float) override {}
    float getDefaultValue() const override { return 0; }
    float getValueForText(const juce::String& text) const override {
        return normalized(text.getDoubleValue());
    }
    juce::String getText(float normalizedValue, int maximumLength) const override {
        const auto text = juce::String(static_cast<double>(normalizedValue) * divisor, 6);
        return maximumLength > 0 ? text.substring(0, maximumLength) : text;
    }
    void publish(double observed) {
        const auto next = normalized(observed);
        if (value.exchange(next, std::memory_order_relaxed) != next)
            sendValueChangedMessageToListeners(next);
    }
private:
    float normalized(double observed) const {
        return static_cast<float>(juce::jlimit(0.0, 1.0, std::isfinite(observed) ? observed / divisor : 0.0));
    }
    const double divisor;
    std::atomic<float> value{0};
};

// Native IDs are stable: gain, fault, trigger, latency (version hint 1).
// Fault choice normalized index/5: none, AV, infinite, slow, memory, corrupt.
// Then controller_test, probe, and the eight observations in declaration order.
// All 14 are within the first 16 native parameters (even with VST3 bypass).
class CrashTestPlugin final : public juce::AudioProcessor, private juce::Timer {
public:
    CrashTestPlugin() : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withInput("Sidechain", juce::AudioChannelSet::stereo(), false)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
        addParameter(gain); addParameter(fault); addParameter(trigger); addParameter(latency);
        addParameter(controllerTest); addParameter(probe);
        for (auto* observation : {observedBpm, observedPpq, observedSignature, observedSamples,
                                  observedMidi, observedNote, observedNoteSample, observedNoteOffset})
            addParameter(observation);
        addParameter(sampleLatency); addParameter(sidechainProbe);
        addParameter(gestureTest);
        addParameter(midiProbe);
        addParameter(singleStall);
        const std::vector<unsigned char> payload(24000, 0x12);
        largeSysex = juce::MidiMessage::createSysExMessage(payload.data(), (int)payload.size());
        startTimer(30);
    }
    ~CrashTestPlugin() override { stopTimer(); }
    const juce::String getName() const override { return "AFM Crash Test"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor(*this); }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override {
        return layout.inputBuses.size() == 2 && layout.outputBuses.size() == 1
            && layout.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
            && layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && (layout.inputBuses[1].isDisabled() || layout.inputBuses[1] == juce::AudioChannelSet::stereo()
                || layout.inputBuses[1] == juce::AudioChannelSet::mono());
    }
    void prepareToPlay(double rate, int maximumBlockSize) override {
        delay.emplace(2, maximumLatency, maximumBlockSize, rate, latencySamples());
        emitted.ensureSize(128 * 1024);
        deferredNoteOff = -1;
        setLatencySamples(latencySamples());
    }
    void releaseResources() override { growth.clear(); }
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override {
        juce::ScopedNoDenormals noDenormals;
        const int samples = latencySamples();
        if (samples != getLatencySamples()) {
            const auto* head = getPlayHead();
            const auto position = head ? head->getPosition() : juce::Optional<juce::AudioPlayHead::PositionInfo>();
            if (isNonRealtime() || !position || !position->getIsPlaying())
                delay->reset(samples);
            setLatencySamples(samples);
        }
        if (controllerTest->get()) {
            // This happens inside the actual plugin audio callback, not in
            // response to an incoming gain write or a protocol echo.
            gain->setValueNotifyingHost(0.37f); // actual linear gain = 0.74
            controllerTest->setValueNotifyingHost(0);
        }
        if (probe->get()) observe(midi);
        if (!singleStall->get()) stalled = false;
        else if (!stalled) { stalled = true; juce::Thread::sleep(60); }
        if (trigger->get() && faultBlockHasSignal(buffer, midi)) {
            switch (fault->getIndex()) {
                case 1:
                   #if JUCE_WINDOWS
                    // A real structured AV, deliberately confined by the test host.
                    RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
                   #else
                    std::abort();
                   #endif
                    break;
                case 2: for (;;) spin.fetch_add(1, std::memory_order_relaxed);
                case 3: juce::Thread::sleep(250); break;
                case 4:
                    // Touch every page, retain 1 MiB/block; bounded to 256 MiB.
                    if (growth.size() < 256) {
                        auto allocation = std::make_unique<unsigned char[]>(1024 * 1024);
                        std::memset(allocation.get(), 0xa5, 1024 * 1024);
                        growth.push_back(std::move(allocation));
                    }
                    break;
                case 5: corruptState.store(true, std::memory_order_release); break;
                default: break;
            }
        }
        const float multiplier = gain->get();
        if (sidechainProbe->get()) {
            // Main arrives on L, detector arrives on R. Arrival indices directly
            // expose sidechain alignment without an envelope or correlation.
            auto detector = getBusBuffer(buffer, true, 1);
            for (int frame = 0; frame < buffer.getNumSamples(); ++frame)
                buffer.setSample(1, frame, detector.getNumChannels() ? detector.getSample(0, frame) : 0.0f);
        }
        const auto channels = juce::jmin(2, buffer.getNumChannels());
        delay->process(buffer.getNumSamples(), samples,
            [&](int channel, int frame) { return channel < channels ? buffer.getSample(channel, frame) : 0.0f; },
            [&](int channel, int frame, float value) {
                if (channel < channels)
                    buffer.setSample(channel, frame, value * multiplier);
            });
        const auto test = midiProbe->getIndex();
        if (test == 0) return;
        emitted.clear();
        if (deferredNoteOff >= 0 && buffer.getNumSamples() > 0) {
            emitted.addEvent(juce::MidiMessage::noteOff(16, deferredNoteOff), 0);
            deferredNoteOff = -1;
        }
        for (const auto event : midi) {
            const auto message = event.getMessage();
            if (!message.isNoteOn()) continue;
            const auto offset = event.samplePosition;
            if (test == 1 && message.getChannel() == 1 && message.getNoteNumber() == 60) {
                const auto note = offset % 128;
                emitted.addEvent(juce::MidiMessage::noteOn(16, note,
                    (juce::uint8)(1 + (offset / 128) % 127)), offset);
                if (offset + 1 < buffer.getNumSamples())
                    emitted.addEvent(juce::MidiMessage::noteOff(16, note), offset + 1);
                else
                    deferredNoteOff = note;
            } else if (test == 2 && message.getChannel() == 16 && buffer.getNumChannels() > 1) {
                const auto encoded = message.getNoteNumber() + (message.getVelocity() - 1) * 128;
                if (offset >= 0 && offset < buffer.getNumSamples() && encoded == offset)
                    buffer.addSample(1, offset, 0.125f);
            } else if (test == 3 && message.getChannel() == 1 && message.getNoteNumber() == 60) {
                for (int i = 0; i < 3; ++i) emitted.addEvent(largeSysex, offset);
            }
        }
        midi.swapWith(emitted);
    }
    void getStateInformation(juce::MemoryBlock& state) override {
        state.reset();
        if (corruptState.load(std::memory_order_acquire)) {
            // Correct magic but truncated payload: genuinely malformed data,
            // not a parameter simulation. Restore rejects it atomically.
            state.append("AFMCRSH1", 8);
            return;
        }
        juce::MemoryOutputStream out(state, false);
        out.write("AFMCRSH1", 8);
        out.writeInt(1);
        out.writeFloat(gain->get());
        out.writeInt(latency->getIndex());
        // Fault and trigger are deliberately transient; reloads are safe.
        out.writeInt(0x13572468);
        out.writeInt(sampleLatency->get());
        out.writeInt(sidechainProbe->get() ? 1 : 0);
        out.writeInt(midiProbe->getIndex());
    }
    void setStateInformation(const void* data, int size) override {
        if (data == nullptr || (size != 24 && size != 32 && size != 36) || std::memcmp(data, "AFMCRSH1", 8) != 0)
            throw std::runtime_error("AFM Crash Test rejected malformed state");
        juce::MemoryInputStream in(data, static_cast<size_t>(size), false);
        in.skipNextBytes(8);
        const int version = in.readInt();
        const float savedGain = in.readFloat();
        const int savedLatency = in.readInt();
        const int checksum = in.readInt();
        const int extraLatency = size >= 32 ? in.readInt() : 0;
        const int detector = size >= 32 ? in.readInt() : 0;
        const int midiMode = size == 36 ? in.readInt() : 0;
        if (version != 1 || !std::isfinite(savedGain) || savedGain < 0 || savedGain > 2
            || savedLatency < 0 || savedLatency > 2 || checksum != 0x13572468
            || extraLatency < 0 || extraLatency > 8192 || detector < 0 || detector > 1 || midiMode < 0 || midiMode > 3)
            throw std::runtime_error("AFM Crash Test rejected malformed state");
        gain->setValueNotifyingHost(savedGain / 2);
        latency->setValueNotifyingHost(static_cast<float>(savedLatency) / 2);
        sampleLatency->setValueNotifyingHost(static_cast<float>(extraLatency) / 8192);
        sidechainProbe->setValueNotifyingHost(static_cast<float>(detector));
        midiProbe->setValueNotifyingHost(static_cast<float>(midiMode) / 3);
        fault->setValueNotifyingHost(0);
        trigger->setValueNotifyingHost(0);
        if (controllerTest->get()) controllerTest->setValueNotifyingHost(0);
        if (probe->get()) probe->setValueNotifyingHost(0);
        corruptState.store(false, std::memory_order_release);
    }
private:
    // Exercise the actual plugin wrapper's editor gesture callbacks without
    // opening a window or using desktop input automation. Inactive by default.
    void traceGesture(const char* phase) {
        const auto path = juce::SystemStats::getEnvironmentVariable("AFM_GESTURE_TRACE", "");
        if (path.isEmpty()) return;
        juce::int64 sample = -1;
        if (auto* head = getPlayHead()) if (auto position = head->getPosition())
            if (auto samples = position->getTimeInSamples()) sample = *samples;
        juce::File(path).appendText("{\"phase\":\"" + juce::String(phase) + "\",\"sample\":"
            + juce::String(sample) + ",\"value\":" + juce::String(gain->get() / 2, 8) + "}\n");
    }
    void timerCallback() override {
        if (!gestureTest->get() && gestureStep == 0) { gestureArmed = true; return; }
        if (gestureStep == 0) {
            if (!gestureArmed) return;
            gestureArmed = false;
            traceGesture("begin");
            gain->beginChangeGesture();
        }
        else if (gestureStep <= 10) {
            gain->setValueNotifyingHost(.5f - .02f * gestureStep);
            traceGesture("value");
        }
        else {
            traceGesture("end");
            gain->endChangeGesture();
            // Keep a held trigger asserted. An explicit low level rearms the
            // fixture so a sustained automation curve emits one gesture.
            gestureStep = 0;
            return;
        }
        ++gestureStep;
    }
    int gestureStep = 0;
    bool gestureArmed = true;
    juce::AudioParameterBool* gestureTest = new juce::AudioParameterBool({"gesture_test", 1}, "Gesture Test", false);
    bool faultBlockHasSignal(juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi) {
        if (sidechainProbe->get()) {
            const auto key = getBusBuffer(buffer, true, 1);
            return key.getNumChannels() != 0 && key.getMagnitude(0, 0, key.getNumSamples()) > 0;
        }
        if (midiProbe->getIndex() == 1)
            return std::any_of(midi.begin(), midi.end(), [](auto event) { return event.getMessage().isNoteOn(); });
        return true;
    }
    void observe(const juce::MidiBuffer& midi) {
        juce::int64 blockSample = 0;
        if (auto* playhead = getPlayHead()) if (auto position = playhead->getPosition()) {
            if (auto bpm = position->getBpm()) observedBpm->publish(*bpm);
            if (auto ppq = position->getPpqPosition()) observedPpq->publish(*ppq);
            if (auto signature = position->getTimeSignature())
                observedSignature->publish(signature->numerator * 64.0 + signature->denominator);
            if (auto sample = position->getTimeInSamples()) {
                blockSample = *sample;
                observedSamples->publish(static_cast<double>(blockSample));
            }
        }
        // Counts all received MIDI events while enabled, including host-generated
        // all-notes-off. Tests should measure a delta from the pre-note count.
        midiEvents += static_cast<uint64_t>(midi.getNumEvents());
        observedMidi->publish(static_cast<double>(midiEvents));
        for (const auto event : midi) {
            const auto message = event.getMessage();
            if (message.isNoteOnOrOff()) {
                observedNote->publish(message.getNoteNumber());
                observedNoteSample->publish(static_cast<double>(blockSample) + event.samplePosition);
                observedNoteOffset->publish(event.samplePosition);
            }
        }
    }
    int latencySamples() const { constexpr std::array values{0, 64, 256}; return values[latency->getIndex()] + sampleLatency->get(); }
    juce::AudioParameterFloat* gain = new juce::AudioParameterFloat({"gain", 1}, "Gain", {0.0f, 2.0f}, 1.0f);
    juce::AudioParameterChoice* fault = new juce::AudioParameterChoice({"fault", 1}, "Fault",
        {"None", "Access violation", "Infinite loop", "Slow processing", "Memory growth", "Corrupt state"}, 0);
    juce::AudioParameterBool* trigger = new juce::AudioParameterBool({"trigger", 1}, "Trigger", false);
    juce::AudioParameterChoice* latency = new juce::AudioParameterChoice({"latency", 1}, "Latency", {"0", "64", "256"}, 0);
    juce::AudioParameterBool* controllerTest = new juce::AudioParameterBool({"controller_test", 1}, "Controller Test", false);
    juce::AudioParameterBool* probe = new juce::AudioParameterBool({"probe", 1}, "Probe", false);
    ObservationParameter* observedBpm = new ObservationParameter("observed_bpm", "Observed BPM", 300);
    ObservationParameter* observedPpq = new ObservationParameter("observed_ppq", "Observed PPQ", 1024);
    ObservationParameter* observedSignature = new ObservationParameter("observed_signature", "Observed Signature", 4096);
    ObservationParameter* observedSamples = new ObservationParameter("observed_samples", "Observed Samples", 1.0e8);
    ObservationParameter* observedMidi = new ObservationParameter("observed_midi", "Observed MIDI", 10000);
    ObservationParameter* observedNote = new ObservationParameter("observed_note", "Observed Note", 127);
    ObservationParameter* observedNoteSample = new ObservationParameter("observed_note_sample", "Observed Note Sample", 1.0e8);
    ObservationParameter* observedNoteOffset = new ObservationParameter("observed_note_offset", "Observed Note Offset", 32768);
    juce::AudioParameterInt* sampleLatency = new juce::AudioParameterInt({"sample_latency", 1}, "Sample Latency", 0, 8192, 0);
    juce::AudioParameterBool* sidechainProbe = new juce::AudioParameterBool({"sidechain_probe", 1}, "Sidechain Probe", false);
    juce::AudioParameterChoice* midiProbe = new juce::AudioParameterChoice({"midi_probe", 1}, "MIDI Probe",
        {"Off", "Encode offset", "Decode offset", "Overflow"}, 0);
    // One late block, as a sample-streaming instrument produces on a page fault: the host must ride it out.
    juce::AudioParameterBool* singleStall = new juce::AudioParameterBool({"single_stall", 1}, "Single Stall", false);
    bool stalled = false; // audio thread only
    juce::MidiBuffer emitted;
    juce::MidiMessage largeSysex;
    int deferredNoteOff = -1;
    static constexpr int maximumLatency = 8192 + 256;
    std::optional<tracktion::graph::RetimingDelay> delay;
    std::atomic<bool> corruptState{false};
    std::atomic<unsigned long long> spin{0};
    uint64_t midiEvents = 0; // audio-thread-only, transient and not serialized
    std::vector<std::unique_ptr<unsigned char[]>> growth;
};
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new CrashTestPlugin(); }
