#pragma once
#include "Session.h"

namespace afm {
class MidiControllers final : private juce::Timer {
public:
    explicit MidiControllers(Session&);
    ~MidiControllers() override;
    var command(const String&, const var&);
    bool input(const String&, const juce::MidiMessage&);
    void drain();
    void refresh();
    void detach();
    juce::Array<te::AudioTrack*> bankTracks() const;
    var capture(bool clear);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    void timerCallback() override;
};
}
