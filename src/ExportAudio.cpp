#include "ExportAudio.h"
#include "BuiltinAnalysisDSP.h"
#include <lame.h>

namespace afm {
using namespace juce;

namespace {
constexpr int blockSize = 4096;

var describeLoudness(const builtin::LoudnessReading& reading) {
    return object({{"integratedLufs", reading.integrated}, {"lra", reading.range}, {"truePeakDb", reading.truePeak}});
}

builtin::LoudnessReading measure(AudioFormatReader& reader) {
    builtin::AnalysisPipeline meter(true);
    meter.prepare(reader.sampleRate);
    AudioBuffer<float> audio((int)reader.numChannels, blockSize);
    for (int64 frame = 0; frame < reader.lengthInSamples; frame += blockSize) {
        const auto length = (int)std::min<int64>(blockSize, reader.lengthInSamples - frame);
        require(reader.read(&audio, 0, length, frame, true, true), "Could not measure export audio");
        const auto* left = audio.getReadPointer(0);
        const auto* right = reader.numChannels == 2 ? audio.getReadPointer(1) : left;
        meter.process(left, right, left, right, length);
        meter.drain();
    }
    // Drain the interpolation tail without introducing another gated block.
    auto result = meter.loudness();
    builtin::TruePeakDetector tail;
    const auto length = (int)std::min<int64>(12, reader.lengthInSamples);
    require(reader.read(&audio, 0, length, reader.lengthInSamples - length, true, true), "Could not measure export tail");
    for (int c = 0; c < audio.getNumChannels(); ++c) {
        for (int i = 0; i < length; ++i) tail.process(c, audio.getSample(c, i));
        for (int i = 0; i < 12; ++i)
            result.truePeak = std::max(result.truePeak, (double)Decibels::gainToDecibels(tail.process(c, 0).peak, -120.0f));
    }
    return result;
}

void writeAifcHeader(OutputStream& stream, int64 frames, int channels, int sampleRate) {
    const auto bytes = frames * channels * 4;
    require(bytes <= 0xffffffffLL - 64, "AIFF-C exceeds its 4 GiB container limit");
    const auto chunk = [&](const char* text) { return stream.write(text, 4); };
    int exponent = 0;
    const auto mantissa = std::frexp((double)sampleRate, &exponent);
    require(chunk("FORM") && stream.writeIntBigEndian((int)(bytes + 64))
        && chunk("AIFC") && chunk("FVER") && stream.writeIntBigEndian(4) && stream.writeIntBigEndian((int)0xa2805140)
        && chunk("COMM") && stream.writeIntBigEndian(24) && stream.writeShortBigEndian((short)channels)
        && stream.writeIntBigEndian((int)frames) && stream.writeShortBigEndian(32)
        && stream.writeShortBigEndian((short)(16382 + exponent))
        && stream.writeInt64BigEndian((int64)(uint64)std::ldexp(mantissa, 64))
        && chunk("fl32") && stream.writeShortBigEndian(0)
        && chunk("SSND") && stream.writeIntBigEndian((int)(bytes + 8))
        && stream.writeIntBigEndian(0) && stream.writeIntBigEndian(0), "Could not write AIFF-C header");
}

class Mp3Encoder {
public:
    Mp3Encoder(OutputStream& output, int rate, int bitrate) : stream(output) {
        require(encoder != nullptr, "Could not allocate MP3 encoder");
        lame_set_in_samplerate(encoder.get(), rate);
        lame_set_out_samplerate(encoder.get(), rate);
        lame_set_num_channels(encoder.get(), 2);
        lame_set_VBR(encoder.get(), vbr_off);
        lame_set_brate(encoder.get(), bitrate);
        lame_set_quality(encoder.get(), 2);
        lame_set_write_id3tag_automatic(encoder.get(), 0);
        require(lame_init_params(encoder.get()) >= 0, "Could not configure MP3 CBR encoder");
    }

    void write(const AudioBuffer<float>& audio, int start, int length) {
        const auto size = lame_encode_buffer_ieee_float(encoder.get(), audio.getReadPointer(0, start),
            audio.getReadPointer(1, start), length, buffer.data(), (int)buffer.size());
        require(size >= 0 && stream.write(buffer.data(), (size_t)size), "Could not encode MP3 samples");
    }

    void finish() {
        const auto size = lame_encode_flush(encoder.get(), buffer.data(), (int)buffer.size());
        require(size >= 0 && stream.write(buffer.data(), (size_t)size), "Could not finish MP3 encoding");
        const auto tagSize = lame_get_lametag_frame(encoder.get(), buffer.data(), buffer.size());
        require(tagSize > 0 && tagSize <= buffer.size() && stream.setPosition(0)
            && stream.write(buffer.data(), tagSize), "Could not write the MP3 duration tag");
    }
private:
    OutputStream& stream;
    std::unique_ptr<lame_global_flags, decltype(&lame_close)> encoder{lame_init(), lame_close};
    std::array<unsigned char, blockSize * 5 / 4 + 7200> buffer{};
};

void encode(AudioFormatReader& source, const File& output, const AudioExportFormat& format, double gainDb, double ceilingDb) {
    require(output.deleteFile(), "Could not clear export staging file");
    auto stream = output.createOutputStream();
    require(stream && stream->openedOk(), "Could not open export file");
    const bool aifc = format.name == "aiff" && format.bitDepth == 32;
    const bool pcm16 = format.bitDepth == 16 && format.name != "ogg";
    std::unique_ptr<AudioFormatWriter> writer;
    std::unique_ptr<Mp3Encoder> mp3;
    if (format.name == "mp3") {
        mp3 = std::make_unique<Mp3Encoder>(*stream, format.sampleRate, format.bitrateKbps);
    } else if (aifc) {
        writeAifcHeader(*stream, source.lengthInSamples, (int)source.numChannels, format.sampleRate);
    } else {
        std::unique_ptr<AudioFormat> codec;
        if (format.name == "aiff") codec = std::make_unique<AiffAudioFormat>();
        else if (format.name == "flac") codec = std::make_unique<FlacAudioFormat>();
        else if (format.name == "ogg") codec = std::make_unique<OggVorbisAudioFormat>();
        else codec = std::make_unique<WavAudioFormat>();
        std::unique_ptr<OutputStream> sink(std::move(stream));
        writer = codec->createWriterFor(sink, AudioFormatWriterOptions{}.withSampleRate(format.sampleRate)
            .withNumChannels(source.numChannels).withBitsPerSample(format.bitDepth).withQualityOptionIndex(format.quality));
        require(writer != nullptr, "Could not create export encoder");
    }

    const auto gain = (float)std::pow(10.0, gainDb / 20.0);
    builtin::LimiterDSP limiter;
    auto limiterValues = builtin::defaultValues(builtin::DynamicsKind::limiter);
    limiterValues[builtin::ceiling] = (float)ceilingDb;
    limiterValues[builtin::truePeak] = 1;
    limiterValues[builtin::stereoLink] = 1;
    limiterValues[builtin::inputGain] = 0;
    const bool limiting = ceilingDb < 1.0;
    limiter.prepare(source.sampleRate, blockSize);
    auto skip = limiting ? limiter.latency(limiterValues) : 0;
    const auto feedFrames = source.lengthInSamples + skip;
    AudioBuffer<float> audio((int)source.numChannels, blockSize);
    AudioBuffer<int> integerAudio((int)source.numChannels, pcm16 ? blockSize : 0);
    std::vector<uint32> interleaved(aifc ? source.numChannels * blockSize : 0);
    Random random(0x41464d);
    std::array<double, 2> error{};
    for (int64 frame = 0; frame < feedFrames; frame += blockSize) {
        const auto count = (int)std::min<int64>(blockSize, feedFrames - frame);
        const auto real = (int)std::clamp<int64>(source.lengthInSamples - frame, 0, count);
        audio.clear();
        if (real != 0) require(source.read(&audio, 0, real, frame, true, true), "Could not read float export source");
        audio.applyGain(0, count, gain);
        if (limiting) limiter.process(audio, count, limiterValues);
        const auto start = std::min(skip, count);
        skip -= start;
        const auto length = count - start;
        if (length == 0) continue;
        if (mp3) {
            mp3->write(audio, start, length);
        } else if (aifc) {
            for (int i = 0; i < length; ++i)
                for (unsigned c = 0; c < source.numChannels; ++c)
                    interleaved[(size_t)i * source.numChannels + c] = ByteOrder::swapIfLittleEndian(
                        std::bit_cast<uint32>(audio.getSample((int)c, i + start)));
            require(stream->write(interleaved.data(), length * source.numChannels * 4), "Could not write AIFF-C samples");
        } else if (pcm16) {
            for (unsigned c = 0; c < source.numChannels; ++c)
                for (int i = 0; i < length; ++i) {
                    const auto input = std::clamp((double)audio.getSample((int)c, i + start), -1.0, 1.0) * 32768.0;
                    const auto shaped = input + (format.dither == "shaped" ? 0.85 * error[c] : 0.0);
                    const auto noise = format.dither == "none" ? 0.0 : random.nextDouble() - random.nextDouble();
                    const auto quantized = std::clamp((int)(format.dither == "none" ? std::trunc(input) : std::round(shaped + noise)),
                        -32768, 32767);
                    error[c] = shaped - quantized;
                    integerAudio.setSample((int)c, i, quantized * 65536);
                }
            const int* channels[] = {integerAudio.getReadPointer(0), integerAudio.getReadPointer(1), nullptr};
            require(writer->write(channels, length), "Could not write PCM samples");
        } else {
            require(writer->writeFromAudioSampleBuffer(audio, start, length), "Could not write export samples");
        }
    }
    if (mp3) mp3->finish();
    if (stream) {
        stream->flush();
        require(stream->getStatus().wasOk(), "Could not finish export file");
    }
}
}

var measureExportLoudness(AudioFormatReader& source) {
    auto levels = describeLoudness(measure(source));
    return object({{"before", levels}, {"after", levels}, {"appliedGainDb", 0.0}});
}

void encodeExport(AudioFormatReader& source, const File& destination, const AudioExportFormat& format, DynamicObject& result) {
    const auto stage = exportStage(destination);
    const auto before = measure(source);
    const bool normalize = format.loudness.isObject();
    const double target = normalize ? (double)format.loudness["targetLufs"] : before.integrated;
    const double peak = normalize ? (double)format.loudness["truePeakDb"] : 0.0;
    if (normalize)
        require(before.integrated > -120.0, "Cannot normalize audio below the loudness gate or shorter than 400 ms");
    double gain = normalize ? target - before.integrated : 0.0;
    double limit = std::min(0.0, peak) - 0.015;
    builtin::LoudnessReading after;
    bool verified = false;
    for (int attempt = 0; attempt < (normalize ? 12 : 1); ++attempt) {
        const bool applyLimiter = normalize && (gain + before.truePeak > limit || attempt != 0);
        encode(source, stage, format, gain, applyLimiter ? limit : 1.0);
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(stage));
        require(reader != nullptr && reader->lengthInSamples >= source.lengthInSamples
            && reader->lengthInSamples <= source.lengthInSamples + (format.name == "mp3" ? 2304 : 0)
            && reader->numChannels == source.numChannels, "Encoded export metadata differs from the render");
        after = measure(*reader);
        if (!normalize || (std::abs(target - after.integrated) <= 0.1 && after.truePeak <= peak)) {
            verified = true;
            break;
        }
        if (after.truePeak > peak) limit -= after.truePeak - peak + 0.03;
        gain += std::clamp(target - after.integrated, -12.0, 12.0);
        if (gain > 100.0) break;
    }
    require(verified, "Could not meet both the loudness target and the true-peak ceiling");
    require(stage.moveFileTo(destination), "Could not publish encoded export");
    auto report = object({{"before", describeLoudness(before)}, {"after", describeLoudness(after)}, {"appliedGainDb", gain}});
    if (normalize) {
        report.getDynamicObject()->setProperty("targetLufs", target);
        report.getDynamicObject()->setProperty("truePeakLimitDb", peak);
        report.getDynamicObject()->setProperty("errorLu", after.integrated - target);
    }
    result.setProperty("loudness", report);
}
}
