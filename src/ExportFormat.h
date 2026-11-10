#pragma once
#include "Commands.h"
namespace afm {
struct AudioExportFormat { String name; int sampleRate, bitDepth; };
inline AudioExportFormat audioExportFormat(const var& p, int defaultBits, const String& subject = "export") {
    AudioExportFormat format{p.hasProperty("format") ? stringField(p, "format") : "wav", 48000, defaultBits};
    require(format.name == "wav" || format.name == "flac", "Supported export formats are wav and flac; MP3 encoding is not bundled");
    if (format.name == "flac") format.bitDepth = 24;
    if (p.hasProperty("sampleRate")) format.sampleRate = integerField(p, "sampleRate", 44100, 96000);
    require(format.sampleRate == 44100 || format.sampleRate == 48000 || format.sampleRate == 96000, "Unsupported " + subject + " sample rate");
    if (p.hasProperty("bitDepth")) format.bitDepth = integerField(p, "bitDepth", 24, 32);
    require(format.bitDepth == 24 || (format.name == "wav" && format.bitDepth == 32),
        "WAV supports 24-bit PCM or 32-bit float; FLAC supports 24-bit PCM");
    return format;
}
}
