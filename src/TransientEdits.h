#pragma once
#include "Warp.h"

namespace afm {
struct TransientSource {
    explicit TransientSource(te::Clip&);
    te::WaveAudioClip& clip;
    juce::File file = clip.getCurrentSourceFile();
    te::AudioFileInfo info = te::AudioFile(clip.edit.engine, file).getInfo();
    te::ClipPosition position = clip.getPosition();
    WarpMap map = readWarp(warpState(clip));
    double startBeat, endBeat, duration, offsetBeats;

    double first() const;
    double last() const;
    double toBeat(double source) const;
    String version() const;
};

String transientSourceVersion(const juce::File&);
}
