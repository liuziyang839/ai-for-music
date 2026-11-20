#pragma once
#include "Session.h"

namespace afm {
struct SourceFade {
    double start = 0, end = 0;
    double length() const { return end - start; }
};
SourceFade sourceClipFade(const te::AudioClipBase&, bool incoming);
void setClipFadeSpans(te::AudioClipBase&, SourceFade in, SourceFade out, double shift);
struct ClipGainPoint {
    double beat, db;
};
std::vector<ClipGainPoint> readClipGain(const te::AudioClipBase&);
void replaceClipGain(te::AudioClipBase&, const std::vector<ClipGainPoint>&);
std::vector<ClipGainPoint> sliceClipGain(const std::vector<ClipGainPoint>&, double first, double last);
void setClipGainEnvelope(te::AudioClipBase&, const var&);
void describeAudioFades(te::AudioClipBase&, juce::DynamicObject&);
void describeAudioProcess(te::AudioClipBase&, juce::DynamicObject&);
var normalizeAudioClip(te::AudioClipBase&, const var&);
void setAudioClip(te::AudioClipBase&, const var&);
var crossfadeClips(te::Clip&, te::Clip&, const var&, bool apply);
}
