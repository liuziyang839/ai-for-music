#include "PitchEdits.h"
#include <chrono>

namespace afm {
juce::var runPitchWorker(const juce::File& configFile) {
    using namespace juce;
    using analysis::need;
    using analysis::record;
    Process::setPriority(Process::LowPriority);
    const auto config = JSON::parse(configFile);
    const File cancel(config["cancelFile"].toString()), progressFile(config["progressFile"].toString()), output(config["output"].toString());
    const auto began = std::chrono::steady_clock::now();
    double last = -1;
    const pitch::Progress progress = [&](double value) {
        need(!cancel.existsAsFile(), "Pitch processing cancelled");
        if (value >= last + .01 || value == 1) {
            progressFile.replaceWithText(JSON::toString(record({{"progress", value}})));
            last = value;
        }
    };
    try {
        const File source(config["source"].toString());
        const auto size = source.getSize();
        const auto modified = source.getLastModificationTime();
        const auto hash = analysis::sha256(source);
        need(config["sourceSha256"].toString().isEmpty() || hash == config["sourceSha256"].toString(), "Pitch source contents changed; analyze again");
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(source));
        need(reader && reader->numChannels > 0 && reader->numChannels <= 8 && reader->sampleRate >= 8000
            && reader->sampleRate <= 192000 && reader->lengthInSamples > 0 && reader->lengthInSamples <= reader->sampleRate * 600,
            "Pitch editing needs 1..8 channels and 0..600 seconds");
        AudioBuffer<float> audio((int)reader->numChannels, (int)reader->lengthInSamples);
        need(reader->read(&audio, 0, audio.getNumSamples(), 0, true, true), "Cannot decode pitch source");
        for (int c = 0; c < audio.getNumChannels(); ++c)
            for (int at = 0; at < audio.getNumSamples(); ++at) need(std::isfinite(audio.getSample(c, at)), "Pitch source has non-finite samples");
        pitch::EditModel model;
        if (config["operation"].toString() == "detect") model = pitch::detect(audio, reader->sampleRate, progress);
        else model = pitch::deserialize(config["model"]);
        var diagnostics;
        if (config["operation"].toString() != "detect") {
            auto rendered = pitch::renderEdits(audio, model, progress);
            WavAudioFormat wave;
            std::unique_ptr<AudioFormatWriter> writer(wave.createWriterFor(output.createOutputStream().release(), reader->sampleRate,
                reader->numChannels, 32, {}, 0));
            need(writer && writer->writeFromAudioSampleBuffer(rendered.audio, 0, rendered.audio.getNumSamples()), "Cannot write pitch cache");
            writer.reset();
            diagnostics = rendered.diagnostics;
        }
        need(!cancel.existsAsFile(), "Pitch processing cancelled");
        need(source.getSize() == size && source.getLastModificationTime() == modified, "Pitch source changed during rendering");
        progress(1);
        return record({{"ok", true}, {"model", pitch::serialize(model)}, {"sourceSha256", hash},
            {"output", output.getFullPathName()}, {"diagnostics", diagnostics},
            {"elapsedSeconds", std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count()}});
    } catch (const std::exception& error) {
        output.deleteFile();
        return record({{"ok", false}, {"cancelled", cancel.existsAsFile()}, {"error", String::fromUTF8(error.what())}});
    }
}
}
