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
struct PitchFrame {
    double seconds = 0, midi = 0, probability = 0, rms = 0;
    int note = -1;
};
std::vector<PitchFrame> trackPitch(const Audio&, const Progress&);
struct ModelOutput {
    int frames = 0, windows = 0;
    double inferenceSeconds = 0, sessionSeconds = 0;
    std::vector<float> notes, onsets, contours;
};
struct PolyphonyOptions {
    // Selected on the tuning split before opening held-out results.
    float onsetThreshold = .5f, frameThreshold = .3f;
    int minimumNoteFrames = 4;
    float independentOnsetThreshold = .65f, harmonicRatio = .8f;
    bool suppressHarmonics = true, captureRawNotes = false;
};
PolyphonyOptions polyphonyOptions(double sensitivity = .5);
String sha256(const File&);
var modelCatalog(const File& applicationFolder, bool licenses = false);
Audio readAudio(const File&, double first, double end, const Progress&, double targetRate = 22050,
                bool preserveChannelAttacks = false);
std::vector<Onset> transients(const File&, double first, double end, double rate, const Progress&);
var melody(const Audio&, const std::vector<Onset>&, bool bends, const Progress&);
var drums(const Audio&, const std::vector<Onset>&, const File& scratch, const Progress&);
var tempo(const Audio&, const std::vector<Onset>&, const Progress&);
var key(const Audio&, const Progress&);
var inspect(const Audio&, const std::vector<Onset>&, const Progress&);
ModelOutput runBasicPitch(const Audio&, const File& applicationFolder, const Progress&, bool capture = true);
inline var notesResult(const std::vector<Note>& notes) {
    juce::Array<var> rows;
    for (const auto& n : notes)
        rows.add(record({{"startSeconds",n.start},{"endSeconds",n.end},{"pitch",n.pitch},{"velocity",n.velocity}}));
    return record({{"notes",rows}});
}
var polyphony(const ModelOutput&, const Progress&, const PolyphonyOptions& = {});
}
