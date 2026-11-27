#pragma once
#include "ExportAudio.h"

namespace afm::sampleEditor {
using juce::AudioBuffer;
using juce::AudioFormatReader;
using juce::File;
using juce::ValueTree;

inline const juce::Identifier stackType{"AFM_SAMPLE_EDITS"};
inline const juce::Identifier stepType{"AFM_SAMPLE_EDIT"};
inline const juce::Identifier sourceProperty{"AFM_SAMPLE_SOURCE"};
inline const juce::Identifier pasteProperty{"AFM_SAMPLE_PASTE_SOURCE"};
inline const juce::Identifier cacheProperty{"AFM_SAMPLE_CACHE"};

struct Range { int start, end; int length() const { return end - start; } };
struct RangeUnmappable : std::runtime_error {
    RangeUnmappable() : std::runtime_error("range_unmappable") {}
};
struct Splice {
    int start, removed, inserted;
    double map(double position, bool right = false) const;
};
using Splices = std::vector<Splice>;
double mapPosition(const Splices&, double, bool right = false);
Splices inverse(const Splices&);

struct Source {
    File file;
    double rate;
    int frames, channels;
};
struct Step {
    String id, op;
    Range range;
    var params;
    bool enabled = true;
    File pasteFile;
    int pasteFrames = 0;
    var result;
    std::optional<juce::PluginDescription> plugin;
    String deviceName;
};
using Steps = std::vector<Step>;
using Progress = std::function<void(double)>;

std::unique_ptr<AudioFormatReader> readerFor(const File&);
Source inspect(const File&);
Range readRange(const var&, int frames);
Range originalRange(Range rendered, int originalFrames, const Splices&);
Step readStep(String id, String op, Range, const var&, File pasteFile, double targetRate);
var describeStep(const Step&);
Splices plan(const Steps&, int frames);
int outputFrames(int frames, const Splices&);
File originalFile(const te::WaveAudioClip&);
Steps readStack(const ValueTree&, const te::Edit&);
String mediaPath(const File&, const File& project);
File renderMetadataFile(const File&, const Steps&);
File cachedRender(const Source&, Steps&, const File& folder, const Progress& = {});
void rebuildMissing(const ValueTree&, const File& projectFolder, te::Engine&);

struct AudioSelection {
    AudioBuffer<float> audio;
    double rate;
};
AudioSelection preview(const Source&, const File& current, const Steps&, Step&, const File& scratch, const Progress& = {});
AudioBuffer<float> readAudio(AudioFormatReader&, Range);
void writeWav(const File&, const AudioBuffer<float>&, double rate);
File freezePasteSource(AudioFormatReader&, Range, const File& project);
var measureSelection(AudioFormatReader&, Range);
var exportSelection(AudioFormatReader&, Range, const File&, const AudioExportFormat&);
var peaks(AudioFormatReader&, Range, int width, int channel);
var zeroCrossing(AudioFormatReader&, int frame, const String& direction);
}
