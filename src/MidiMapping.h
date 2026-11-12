#pragma once
#include "Session.h"

namespace afm {
// MIDI callbacks publish accepted values through the atomic live DSP override.
// Source-time gesture/undo events and persistence use the host message thread.
class MidiMapping final : private juce::Timer {
public:
    explicit MidiMapping(Session&);
    ~MidiMapping() override;
    var command(const String&, const var&);
    bool input(const String& device, const juce::MidiMessage&, bool enabled);
    bool hasInputWork() const;
    bool inputEnabled(const String&) const;
    bool replayInput(const String&, const juce::MidiMessage&, double seconds);
    void setRuntimeMappings(const juce::Array<var>&);
    void setBankOffset(int);
    var focus() const;
    void refresh();
    void refreshInputs();
    void detach(bool stopInput = false);
    void drain();
    void enableTest();
    void enableLatencyTest();
    void clearLatencyObservation(); // Called only after audio/context quiescence.
    void processTestInput(juce::MidiBuffer&);
    bool testing() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    void timerCallback() override;
};
}
