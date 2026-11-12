#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <functional>
#include <vector>
#include <stdexcept>

namespace afm::analysis {
using juce::File;
using juce::String;
using juce::var;
inline var record(std::initializer_list<std::pair<juce::Identifier, var>> fields) {
    auto* value = new juce::DynamicObject;
    for (const auto& field : fields) value->setProperty(field.first, field.second);
    return var(value);
}
inline void need(bool condition, const String& error) {
    if (!condition) throw std::runtime_error(error.toStdString());
}
using Progress = std::function<void(double, const String&)>;
struct Audio {
    std::vector<float> samples;
    double rate = 22050;
    double seconds() const { return samples.size() / rate; }
};
struct Onset { double seconds = 0, strength = 0; };
struct Note { double start = 0, end = 0; int pitch = 60, velocity = 100; };
struct ModelOutput {
    int frames = 0, windows = 0;
    double inferenceSeconds = 0, sessionSeconds = 0;
    std::vector<float> notes, onsets, contours;
};
String sha256(const File&);
var modelCatalog(const File& applicationFolder, bool licenses = false);
Audio readAudio(const File&, double first, double end, const Progress&);
std::vector<Onset> transients(const File&, double first, double end, double rate, const Progress&);
var melody(const Audio&, const std::vector<Onset>&, bool bends, const Progress&);
var drums(const Audio&, const std::vector<Onset>&, const File& scratch, const Progress&);
var tempo(const Audio&, const std::vector<Onset>&, const Progress&);
var key(const Audio&, const Progress&);
var inspect(const Audio&, const std::vector<Onset>&, const Progress&);
ModelOutput runBasicPitch(const Audio&, const File& applicationFolder, const Progress&, bool capture = true);
var notesResult(const std::vector<Note>&);
}
