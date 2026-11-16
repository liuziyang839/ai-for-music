#pragma once
#include "Session.h"

namespace afm {
String automationMode(const te::Track&);
bool automationWriting(te::AudioTrack&);

// Message-thread policy. DSP continues using the existing atomic live override.
class AutomationModes final : private juce::Timer, private te::AutomatableParameter::Listener {
public:
    explicit AutomationModes(Session&);
    ~AutomationModes();
    void refresh();
    void playbackStarted();
    bool finishPass();
    bool begin(te::AutomatableParameter&);
    void update(te::AutomatableParameter&, float);
    void end(te::AutomatableParameter&, bool cancel = false);
    bool owns(te::AutomatableParameter&) const;
    double clockPosition() const { return position(); }
private:
    struct Binding {
        te::Plugin::Ptr owner;
        te::AutomatableParameter::Ptr parameter;
        te::Track::Ptr track;
        bool nativeTouch = false, nativeTimed = false, nativeHolds = false;
        float nativeBefore = 0;
    };
    struct Recording {
        Binding binding;
        juce::ValueTree before, reference, segmentBefore;
        float initial = 0, value = 0, latest = 0;
        double start = 0, lastChange = 0, lastClock = 0;
        std::optional<double> nativeClock;
        std::vector<std::pair<double, float>> samples;
        std::optional<size_t> firstInput;
        bool active = false;
    };
    Session& session;
    std::map<te::AutomatableParameter*, Binding> bindings;
    std::map<te::AutomatableParameter*, Recording> recorded;
    bool playing = false, internal = false;
    double position() const;
    double gesturePosition() const;
    double glide() const;
    bool writable(const Binding&) const;
    void startSegment(Recording&, double);
    void advance(Recording&, double, float, bool input = false);
    void closeSegment(Recording&, double, bool returnToCurve);
    void timerCallback() override;
    void curveHasChanged(te::AutomatableParameter&) override {}
    bool wantsAsyncValueNotification() const noexcept override { return false; }
    void parameterChangeGestureBegin(te::AutomatableParameter&) override;
    void parameterChangeGestureEnd(te::AutomatableParameter&) override;
};
}
