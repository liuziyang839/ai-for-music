#pragma once
#include "PitchTypes.h"

namespace afm::pitch {
struct CurvePoint {
    double seconds = 0, nativeMidi = 60, baseMidi = 60, baseFormant = 0;
};
struct TimePoint { double source = 0, target = 0; };
struct Blob {
    juce::String id;
    double first = 0, end = 0, centre = 60;
    double transpose = 0, quantize = 0, quantizeShift = 0, drift = 0, vibrato = 1, formant = 0;
    bool preserveFormants = true;
    std::vector<CurvePoint> curve;
    std::vector<TimePoint> time;
};
struct EditModel {
    double sampleRate = 48000, duration = 0;
    bool monophonic = false;
    double harmonicFraction = 0, voicedFraction = 0;
    std::vector<Blob> blobs;
};
EditModel detect(const juce::AudioBuffer<float>&, double sampleRate, const Progress& = {});
juce::var serialize(const EditModel&);
EditModel deserialize(const juce::var&);
void validate(const EditModel&);
double targetTime(const Blob&, double sourceSeconds);
std::vector<double> targetMidis(const Blob&);
bool edited(const Blob&);
void reset(Blob&);
void flatten(Blob&);
void split(EditModel&, const juce::String& id, double sourceSeconds);
void merge(EditModel&, const std::vector<juce::String>& ids);
RenderResult renderEdits(const juce::AudioBuffer<float>&, const EditModel&, const Progress& = {});
}
