#pragma once
#include "SampleEditorDSP.h"
#include "ClipFades.h"
#include "Warp.h"

namespace afm::sampleEditor {
struct Point { double frame, db; };
struct Timeline {
    double first = 0, last = 0;
    SourceFade in, out;
    std::vector<Point> gain;
    WarpMap anchors;

    static Timeline capture(const te::WaveAudioClip&, double rate);
    static Timeline decode(const var&);
    var encode() const;
    void transform(const Splices&, double rate);
    double sourceFrameAt(const te::WaveAudioClip&, te::TimePosition, double rate) const;
    te::TimePosition timeAt(const te::WaveAudioClip&, double frame, double rate) const;
    te::ClipPosition position(const te::WaveAudioClip&, double rate) const;
    void apply(te::WaveAudioClip&, double rate) const;
};
Timeline originalTimeline(const te::WaveAudioClip&, const ValueTree&, double rate, const Splices&);
}
