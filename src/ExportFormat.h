#pragma once
#include "Commands.h"
namespace afm {
struct AudioExportFormat { String name; int sampleRate, bitDepth; };
inline AudioExportFormat audioExportFormat(const var& p, int defaultBits, const String& subject = "export", int projectRate = 48000) {
    AudioExportFormat format{p.hasProperty("format") ? stringField(p, "format") : "wav", projectRate, defaultBits};
    require(format.name == "wav" || format.name == "flac", "Supported export formats are wav and flac; MP3 encoding is not bundled");
    if (format.name == "flac") format.bitDepth = 24;
    if (p.hasProperty("sampleRate")) format.sampleRate = integerField(p, "sampleRate", 44100, 96000);
    require(format.sampleRate == 44100 || format.sampleRate == 48000 || format.sampleRate == 96000, "Unsupported " + subject + " sample rate");
    if (p.hasProperty("bitDepth")) format.bitDepth = integerField(p, "bitDepth", 24, 32);
    require(format.bitDepth == 24 || (format.name == "wav" && format.bitDepth == 32),
        "WAV supports 24-bit PCM or 32-bit float; FLAC supports 24-bit PCM");
    return format;
}
inline int exportSampleRate(const te::Edit& edit) {
    return (int)edit.state.getProperty("AFM_PROJECT_SAMPLE_RATE", 48000);
}
inline void requireExportSpace(const juce::File& output, double seconds, const AudioExportFormat& format, int files) {
    const auto bytes = std::ceil(seconds * format.sampleRate + 1.0) * 2.0 * (format.bitDepth / 8) * files;
    const auto free = output.getBytesFreeOnVolume();
    require(std::isfinite(bytes) && bytes > 0 && (free < 0 || bytes + 1024 * 1024 <= (double)free),
        "Not enough free space for this export");
}
}
