#include "SyntheticDrums.h"
#include <array>
#include <cmath>
#include <stdexcept>

namespace afm {
std::vector<SyntheticDrum> generateSyntheticKit(const juce::File& folder, int style) {
    using namespace juce;
    struct Drum { int note, kind, choke; const char* name; double frequency, seconds; };
    constexpr Drum drums[]{
        {36,0,0,"底鼓",48,1.0}, {38,1,0,"军鼓",180,.4}, {39,2,0,"拍手",0,.35},
        {42,3,1,"闭镲",0,.09}, {46,3,1,"开镲",0,.65}, {41,4,0,"低通鼓",85,.5},
        {45,4,0,"中通鼓",130,.4}, {48,4,0,"高通鼓",195,.3}, {56,5,0,"牛铃",540,.35},
        {37,6,0,"鼓边",930,.08}, {40,1,0,"电子军鼓",240,.28}, {43,4,0,"落地通鼓",100,.5},
        {44,3,1,"脚踏镲",0,.06}, {47,4,0,"中高通鼓",160,.35}, {49,3,0,"碎音镲",0,1.2},
        {51,5,0,"金属叮音",740,.8},
    };
    if ((style != 808 && style != 909) || !folder.createDirectory().wasOk())
        throw std::runtime_error("Could not prepare the synthetic kit folder");
    std::vector<SyntheticDrum> result;
    for (size_t index = 0; index < std::size(drums); ++index) {
        const auto& drum = drums[index];
        constexpr double rate = 48000;
        const auto frames = (int)std::lround(drum.seconds * rate);
        AudioBuffer<float> audio(1, frames);
        uint32_t random = (uint32_t)(style * 65537 + drum.note * 3571);
        double phase = 0, low = 0;
        const auto square = [](double phase) { return std::sin(phase) >= 0 ? 1.0 : -1.0; };
        for (int frame = 0; frame < frames; ++frame) {
            random = random * 1664525u + 1013904223u;
            const auto noise = (double)(random >> 8) / 8388608.0 - 1;
            const auto t = frame / rate, twoPi = MathConstants<double>::twoPi;
            low += .12 * (noise - low);
            double value = 0;
            if (drum.kind == 0) {
                const auto frequency = drum.frequency + (style == 808 ? 115 : 160) * std::exp(-t * 42);
                phase += twoPi * frequency / rate;
                value = std::sin(phase) * std::exp(-t * (style == 808 ? 5 : 8)) + .12 * noise * std::exp(-t * 180);
                if (style == 909) value = std::tanh(value * 1.5) / std::tanh(1.5);
            } else if (drum.kind == 1) {
                value = (.35 * std::sin(twoPi * drum.frequency * t) + .65 * (noise - low)) * std::exp(-t * (style == 808 ? 13 : 17));
            } else if (drum.kind == 2) {
                double envelope = .25 * std::exp(-t * 20);
                for (const auto onset : {0.0, .011, .023}) if (t >= onset) envelope += .5 * std::exp(-(t - onset) * 190);
                value = (noise - low) * envelope;
            } else if (drum.kind == 3) {
                double metal = 0;
                for (const auto frequency : {421, 563, 763, 1013, 1367, 1859})
                    metal += square(twoPi * frequency * (style == 808 ? 1 : 1.13) * t) / 12;
                value = (metal + .5 * (noise - low)) * std::exp(-t * 7 / drum.seconds);
            } else if (drum.kind == 4) {
                phase += twoPi * drum.frequency * (1 + .7 * std::exp(-t * 35)) / rate;
                value = (.85 * std::sin(phase) + .1 * noise * std::exp(-t * 60)) * std::exp(-t * 6 / drum.seconds);
            } else if (drum.kind == 5) {
                value = .4 * (square(twoPi * drum.frequency * t) + square(twoPi * drum.frequency * 1.48 * t)) * std::exp(-t * 7 / drum.seconds);
            } else value = (.55 * std::sin(twoPi * drum.frequency * t) + .4 * noise) * std::exp(-t * 90);
            const auto fade = std::min(1.0, (frames - 1 - frame) / 96.0);
            audio.setSample(0, frame, (float)jlimit(-.95, .95, value * .8 * fade));
        }
        const auto file = folder.getChildFile(String(drum.note) + ".wav");
        if (file.existsAsFile() && !file.deleteFile()) throw std::runtime_error("Could not replace a synthetic drum file");
        std::unique_ptr<OutputStream> stream = file.createOutputStream();
        WavAudioFormat wav;
        const auto options = AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(16);
        auto writer = wav.createWriterFor(stream, options);
        if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, frames)) throw std::runtime_error("Could not write a synthetic drum file");
        result.push_back({drum.note, drum.choke, String::fromUTF8(drum.name), file});
    }
    return result;
}
juce::ValueTree syntheticKitPresetAssets(const juce::File& folder, int style) {
    using namespace juce;
    ValueTree result("SAMPLER_ASSETS");
    const auto kit = generateSyntheticKit(folder, style);
    AudioFormatManager formats;
    formats.registerBasicFormats();
    for (size_t slot = 0; slot < kit.size(); ++slot) {
        const auto& sound = kit[slot];
        MemoryBlock data;
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(sound.file));
        if (!reader || !sound.file.loadFileAsData(data)) throw std::runtime_error("Could not capture a synthetic preset sample");
        ValueTree asset("SAMPLE_ASSET");
        asset.setProperty("filename", sound.file.getFileName(), nullptr);
        asset.setProperty("data", var(data), nullptr);
        result.appendChild(asset, nullptr);
        ValueTree pad("AFM_DRUM_PAD");
        pad.setProperty("note", sound.note, nullptr); pad.setProperty("slot", (int)slot, nullptr);
        pad.setProperty("name", sound.name, nullptr); pad.setProperty("assetIndex", (int)slot, nullptr);
        pad.setProperty("choke", sound.choke, nullptr);
        pad.setProperty("startSeconds", 0.0, nullptr);
        pad.setProperty("endSeconds", reader->lengthInSamples / reader->sampleRate, nullptr);
        result.appendChild(pad, nullptr);
    }
    return result;
}
}
