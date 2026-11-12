#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include "AnalysisTypes.h"

namespace afm::pitch {
struct ControlPoint { double seconds = 0, semitones = 0; };
double controlAt(const std::vector<ControlPoint>&, double seconds);
struct RenderOptions {
    juce::String engine = "hybrid";
    double semitones = 0, timeRatio = 1, formantSemitones = 0;
    bool preserveFormants = true;
    std::vector<ControlPoint> pitchCurve, formantCurve;
};
struct RenderResult {
    juce::AudioBuffer<float> audio;
    int trimmedFrames = 0, generatedFrames = 0;
    double processingSeconds = 0;
    juce::String version;
    juce::var diagnostics;
};
using Progress = std::function<void(double)>;
RenderResult render(const juce::AudioBuffer<float>&, double sampleRate, const RenderOptions&, const Progress& = {});
analysis::Audio trackingAudio(const juce::AudioBuffer<float>&, double sampleRate);
struct Material {
    std::vector<analysis::PitchFrame> frames;
    double harmonicFraction = 0, voicedFraction = 0;
    bool monophonic = false;
};
Material classify(const juce::AudioBuffer<float>&, double sampleRate, const Progress& = {});
RenderResult psola(const juce::AudioBuffer<float>&, double sampleRate, const RenderOptions&, const Material&, const Progress&);
}
