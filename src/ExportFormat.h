#pragma once
#include "Commands.h"
namespace afm {
struct AudioExportFormat {
    String name;
    int sampleRate, bitDepth;
    int quality = 5, bitrateKbps = 192;
    String dither = "none";
    var loudness;
    bool floatingPoint() const { return bitDepth == 32 || name == "ogg"; }
    bool needsFloatSource() const {
        return name == "ogg" || name == "mp3" || name == "aiff" || bitDepth == 16 || loudness.isObject();
    }
    String workerOptions() const {
        return juce::JSON::toString(object({{"quality", quality}, {"bitrateKbps", bitrateKbps}, {"dither", dither}, {"loudness", loudness}}), true);
    }
};
inline AudioExportFormat audioExportFormat(const var& p, int defaultBits, const String& subject = "export", int projectRate = 48000) {
    AudioExportFormat format{p.hasProperty("format") ? stringField(p, "format") : "wav", projectRate, defaultBits};
    require(format.name == "wav" || format.name == "flac" || format.name == "aiff" || format.name == "ogg" || format.name == "mp3",
        "Supported export formats are wav, aiff, flac, ogg and mp3");
    if (format.name == "flac") format.bitDepth = 24;
    if (format.name == "mp3") format.bitDepth = 32;
    if (format.name == "ogg") format.bitDepth = 16; // JUCE's decoder reports a nominal 16 bits.
    if (p.hasProperty("sampleRate")) format.sampleRate = integerField(p, "sampleRate", 44100, 96000);
    require(format.sampleRate == 44100 || format.sampleRate == 48000 || format.sampleRate == 96000, "Unsupported " + subject + " sample rate");
    if (p.hasProperty("bitDepth")) {
        require(format.name != "ogg" && format.name != "mp3", "Bit depth is only available for PCM or FLAC");
        format.bitDepth = integerField(p, "bitDepth", 16, 32);
    }
    const bool pcm = format.name == "wav" || format.name == "aiff";
    require(format.name == "ogg" || format.name == "mp3" || format.bitDepth == 24 || (pcm && (format.bitDepth == 16 || format.bitDepth == 32)),
        "WAV and AIFF support 16-bit or 24-bit PCM or 32-bit float; FLAC supports 24-bit PCM");
    if (p.hasProperty("quality")) {
        require(format.name == "ogg", "quality requires Ogg Vorbis");
        format.quality = integerField(p, "quality", 0, 10);
    }
    if (p.hasProperty("bitrateKbps")) {
        require(format.name == "mp3", "bitrateKbps requires MP3");
        format.bitrateKbps = integerField(p, "bitrateKbps", 128, 320);
        const std::array rates{128, 160, 192, 224, 256, 320};
        require(std::find(rates.begin(), rates.end(), format.bitrateKbps) != rates.end(), "Unsupported MP3 CBR bitrate");
    }
    require(format.name != "mp3" || format.sampleRate != 96000, "MP3 supports 44100 or 48000 Hz");
    if (pcm && format.bitDepth == 16) format.dither = "tpdf";
    if (p.hasProperty("dither")) {
        require(pcm && format.bitDepth == 16, "Dither requires 16-bit WAV or AIFF");
        format.dither = stringField(p, "dither");
        require(format.dither == "none" || format.dither == "tpdf" || format.dither == "shaped",
            "Dither must be none, tpdf or shaped");
    }
    if (p.hasProperty("loudness")) {
        const auto& loudness = p["loudness"];
        require(loudness.isObject() && stringField(loudness, "mode") == "normalize", "Loudness mode must be normalize");
        numberField(loudness, "targetLufs", -70, 0);
        numberField(loudness, "truePeakDb", -20, 0);
        if (subject != "stem") format.loudness = loudness;
    }
    return format;
}
inline juce::File floatExportSource(const juce::File& output) {
    return output.getSiblingFile(output.getFileName() + ".source.wav");
}
inline juce::File exportStage(const juce::File& output) {
    return output.getSiblingFile(output.getFileNameWithoutExtension() + ".partial" + output.getFileExtension());
}
inline int exportSampleRate(const te::Edit& edit) {
    return (int)edit.state.getProperty("AFM_PROJECT_SAMPLE_RATE", 48000);
}
inline void requireExportSpace(const juce::File& output, double seconds, const AudioExportFormat& format, int files) {
    const auto bytes = std::ceil(seconds * format.sampleRate + 1.0) * 2.0
        * ((format.name == "ogg" ? 4 : format.bitDepth / 8) * files + (format.needsFloatSource() ? 4 : 0));
    const auto free = output.getBytesFreeOnVolume();
    require(std::isfinite(bytes) && bytes > 0 && (free < 0 || bytes + 1024 * 1024 <= (double)free),
        "Not enough free space for this export");
}
}
