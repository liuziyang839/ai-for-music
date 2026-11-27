#include "SampleEditorDSP.h"
#include "SampleEditorPlugin.h"
#include "BuiltinAnalysisDSP.h"
#include "PitchTypes.h"
#include <limits>
#include <numeric>
#include <juce_cryptography/juce_cryptography.h>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <filesystem>
#endif

namespace afm::sampleEditor {
using namespace juce;

namespace {
constexpr int maxFrames = 32 * 1024 * 1024;
constexpr int blockSize = 16384;

int frameCount(int64 frames) {
    require(frames > 0 && frames <= maxFrames, "Sample audio must contain 1 to 33554432 frames");
    return (int)frames;
}

float db(double amplitude) {
    return Decibels::gainToDecibels((float)amplitude, -120.0f);
}

class SelectionLoudness {
public:
    explicit SelectionLoudness(double rate) { silence.clear(); meter.prepare(rate); }

    void process(const AudioBuffer<float>& audio, int first, int count) {
        const auto* left = audio.getReadPointer(0, first);
        const auto* right = audio.getNumChannels() == 2 ? audio.getReadPointer(1, first) : silence.getReadPointer(0);
        meter.process(left, right, left, right, count);
        meter.drain();
    }

    builtin::LoudnessReading finish() {
        const auto* zero = silence.getReadPointer(0);
        auto reading = meter.loudness();
        // Flush the true-peak filter without contributing padded samples to LUFS.
        meter.setRunning(false);
        meter.process(zero, zero, zero, zero, blockSize);
        meter.drain();
        reading.truePeak = meter.loudness().truePeak;
        return reading;
    }

private:
    builtin::AnalysisPipeline meter{true};
    AudioBuffer<float> silence{1, blockSize};
};

builtin::LoudnessReading measureLoudness(const AudioBuffer<float>& audio, double rate, Range range, const Progress& progress) {
    SelectionLoudness meter(rate);
    for (int at = range.start; at < range.end; at += blockSize) {
        const int frames = std::min(blockSize, range.end - at);
        meter.process(audio, at, frames);
        if (progress) progress((double)(at + frames - range.start) / range.length());
    }
    return meter.finish();
}

bool needsDiagnostics(const Step& step) {
    return step.enabled && (step.op == "plugin" || (step.op == "normalize" && step.params["mode"].toString() == "lufs"));
}

Range mappedRange(const Step& step, const Splices& splices) {
    const auto first = (int)std::llround(mapPosition(splices, step.range.start, true));
    const auto end = (int)std::llround(mapPosition(splices, step.range.end));
    return {first, std::max(first, end)};
}

int pasteOverwrite(const Step& step, int start, int frames) {
    return step.params["mode"].toString() == "overwrite" ? std::min(step.pasteFrames, frames - start) : 0;
}

Splices stepSplices(const Step& step, Range range, int frames) {
    if (step.op == "plugin" && range.length() > 0 && range.end == frames && step.result.hasProperty("tailFrames")) {
        const auto tail = integerField(step.result, "tailFrames", 0, maxFrames - frames);
        if (tail > 0) return {{frames, 0, tail}};
    }
    if (step.op == "crop") {
        require(range.length() > 0, "Crop selection was removed by an earlier edit");
        return {{range.end, frames - range.end, 0}, {0, range.start, 0}};
    }
    if (step.op == "delete") return {{range.start, range.length(), 0}};
    if (step.op == "insert_silence") return {{range.start, 0, integerField(step.params, "samples", 1, maxFrames)}};
    if (step.op == "paste") {
        const int removed = pasteOverwrite(step, range.start, frames);
        return step.pasteFrames == removed ? Splices{} : Splices{{range.start + removed, 0, step.pasteFrames - removed}};
    }
    if (step.op == "time_stretch" && range.length() > 0)
        return {{range.start, range.length(), std::max(1, (int)std::llround(range.length() * numberField(step.params, "ratio", .25, 4)))}};
    return {};
}

AudioBuffer<float> convertRate(const AudioBuffer<float>& input, double from, double to, int frames, int channels) {
    AudioBuffer<float> output(channels, frames);
    for (int channel = 0; channel < channels; ++channel) {
        const auto* src = input.getReadPointer(std::min(channel, input.getNumChannels() - 1));
        auto* dst = output.getWritePointer(channel);
        if (from == to) {
            std::copy_n(src, frames, dst);
        } else {
            LagrangeInterpolator interpolator;
            constexpr auto latency = (int)LagrangeInterpolator::getBaseLatency();
            const auto primingFrames = std::min(latency, input.getNumSamples());
            float discarded[latency];
            interpolator.process(1.0, src, discarded, latency, input.getNumSamples(), 0);
            interpolator.process(from / to, src + primingFrames, dst, frames, input.getNumSamples() - primingFrames, 0);
        }
    }
    return output;
}

void replace(AudioBuffer<float>& audio, const Splice& splice, const AudioBuffer<float>* replacement = nullptr) {
    if (splice.removed == splice.inserted) {
        if (replacement)
            for (int c = 0; c < audio.getNumChannels(); ++c)
                audio.copyFrom(c, splice.start, *replacement, c, 0, splice.inserted);
        return;
    }
    const auto tail = splice.start + splice.removed;
    AudioBuffer<float> next(audio.getNumChannels(), frameCount((int64)audio.getNumSamples() - splice.removed + splice.inserted));
    for (int c = 0; c < audio.getNumChannels(); ++c) {
        next.copyFrom(c, 0, audio, c, 0, splice.start);
        if (replacement) next.copyFrom(c, splice.start, *replacement, c, 0, splice.inserted);
        else next.clear(c, splice.start, splice.inserted);
        next.copyFrom(c, splice.start + splice.inserted, audio, c, tail, audio.getNumSamples() - tail);
    }
    audio = std::move(next);
}

te::AudioFadeCurve::Type fadeCurve(const String& curve) {
    if (curve == "equal_power") return te::AudioFadeCurve::convex;
    if (curve == "exponential" || curve == "slow") return te::AudioFadeCurve::concave;
    if (curve == "smooth") return te::AudioFadeCurve::sCurve;
    require(curve == "linear", "Unknown sample fade curve");
    return te::AudioFadeCurve::linear;
}

void applyStep(AudioBuffer<float>& audio, double rate, Step& step, Range range,
               const Splices& splices, const File& scratch, const Progress& progress) {
    const auto& op = step.op;
    if (op == "paste") {
        auto reader = readerFor(step.pasteFile);
        const Range paste{(int)step.params["sourceStart"], (int)step.params["sourceEnd"]};
        require(step.pasteFrames == std::max(1LL, std::llround(paste.length() * rate / reader->sampleRate)),
            "Clipboard source sample rate changed after the edit was created");
        auto input = readAudio(*reader, paste);
        auto converted = convertRate(input, reader->sampleRate, rate, step.pasteFrames, audio.getNumChannels());
        if (audio.getNumChannels() == 1 && input.getNumChannels() == 2) {
            AudioBuffer<float> right(input.getArrayOfWritePointers() + 1, 1, input.getNumSamples());
            auto convertedRight = convertRate(right, reader->sampleRate, rate, step.pasteFrames, 1);
            converted.addFrom(0, 0, convertedRight, 0, 0, step.pasteFrames);
            converted.applyGain(0.5f);
        }
        const auto overwritten = pasteOverwrite(step, range.start, audio.getNumSamples());
        replace(audio, {range.start, overwritten, step.pasteFrames}, &converted);
        return;
    }
    if (op == "delete" || op == "crop" || op == "insert_silence") {
        for (const auto& splice : splices) replace(audio, splice);
        return;
    }
    const int count = range.length();
    if (count == 0) {
        if (needsDiagnostics(step)) step.result = object({{"kind", op == "plugin" ? "plugin" : "lufs"}, {"skipped", true}});
        return;
    }
    if (op == "plugin") {
        const auto rendered = processOfflinePlugin(audio, rate, range, step, scratch, progress);
        const auto tail = rendered.getNumSamples() - count;
        if (tail == 0 || range.end == audio.getNumSamples()) {
            replace(audio, {range.start, count, count + tail}, &rendered);
        } else {
            for (int ch = 0; ch < audio.getNumChannels(); ++ch) {
                audio.copyFrom(ch, range.start, rendered, ch, 0, count);
                audio.addFrom(ch, range.end, rendered, ch, count, tail);
            }
        }
        return;
    }
    if (op == "pitch_shift" || op == "time_stretch") {
        pitch::RenderOptions options;
        options.engine = "rubberband";
        options.preserveFormants = false;
        const int frames = splices.empty() ? count : splices.front().inserted;
        options.timeRatio = (double)frames / count;
        options.semitones = (double)step.params["semitones"] + (double)step.params["cents"] / 100;
        if (options.timeRatio == 1 && options.semitones == 0) return;
        AudioBuffer<float> section(audio.getArrayOfWritePointers(), audio.getNumChannels(), range.start, count);
        const auto rendered = pitch::render(section, rate, options, progress);
        require(rendered.audio.getNumSamples() == frames, "Unexpected stretch output length");
        replace(audio, {range.start, count, frames}, &rendered.audio);
    } else if (op == "gain") {
        audio.applyGain(range.start, count, Decibels::decibelsToGain((float)step.params["db"], -121.0f));
    } else if (op == "normalize") {
        if (step.params["mode"].toString() == "lufs") {
            require(count >= .4 * rate, "LUFS normalization needs at least 400 ms of audio above the loudness gate");
            const bool hasCeiling = step.params.hasProperty("truePeakDb");
            const auto reading = measureLoudness(audio, rate, range, [&](double fraction) {
                if (progress) progress(hasCeiling ? .5 * fraction : fraction);
            });
            require(reading.integrated > -120., "LUFS normalization needs at least 400 ms of audio above the loudness gate");
            const double desired = (double)step.params["targetLufs"] - reading.integrated;
            const double peakGain = hasCeiling
                ? (double)step.params["truePeakDb"] - reading.truePeak : desired;
            bool limited = peakGain < desired;
            const auto scale = (float)std::pow(10., std::min(peakGain, desired) / 20.);
            double applied = scale;
            audio.applyGain(range.start, count, scale);
            if (hasCeiling) {
                const double ceiling = step.params["truePeakDb"];
                // The meter's float interpolation can round upward after a
                // legal scalar gain. Check the actual samples before publication.
                for (int attempt = 0;; ++attempt) {
                    const auto truePeak = measureLoudness(audio, rate, range, [&](double fraction) {
                        if (progress) progress(.5 + (attempt + fraction) / 6);
                    }).truePeak;
                    if (truePeak <= ceiling) break;
                    require(attempt < 2, "Could not meet the sample true-peak ceiling");
                    const auto correction = std::nextafter((float)std::pow(10., (ceiling - truePeak - 0.000002) / 20.), 0.0f);
                    audio.applyGain(range.start, count, correction);
                    applied *= correction;
                    limited = true;
                }
            }
            step.result = object({{"kind", "lufs"}, {"measuredLufs", reading.integrated}, {"measuredTruePeakDb", reading.truePeak},
                {"appliedGainDb", 20. * std::log10(applied)}, {"truePeakLimited", limited}});
            return;
        }
        float peak = 0;
        for (int c = 0; c < audio.getNumChannels(); ++c)
            peak = std::max(peak, audio.getMagnitude(c, range.start, count));
        if (peak > 0) audio.applyGain(range.start, count, Decibels::decibelsToGain((float)step.params["targetDb"]) / peak);
    } else if (op == "fade_in" || op == "fade_out") {
        const auto curve = fadeCurve(step.params["curve"].toString());
        for (int i = 0; i < count; ++i) {
            const float alpha = op == "fade_in" ? (float)i / std::max(1, count - 1) : (float)(count - 1 - i) / std::max(1, count - 1);
            const float gain = te::AudioFadeCurve::alphaToGainForType(curve, alpha);
            for (int c = 0; c < audio.getNumChannels(); ++c) audio.getWritePointer(c, range.start)[i] *= gain;
        }
    } else if (op == "silence") {
        audio.clear(range.start, count);
    } else if (op == "reverse") {
        audio.reverse(range.start, count);
    } else if (op == "invert") {
        audio.applyGain(range.start, count, -1.0f);
    } else if (op == "dc_remove") {
        for (int c = 0; c < audio.getNumChannels(); ++c) {
            auto* samples = audio.getWritePointer(c, range.start);
            const float mean = (float)(std::accumulate(samples, samples + count, 0.0) / count);
            for (int i = 0; i < count; ++i) samples[i] -= mean;
        }
    }
}

AudioBuffer<float> render(const Source& source, Steps& steps, const File& scratch, const Progress& progress) {
    auto reader = readerFor(source.file);
    require(reader->lengthInSamples == source.frames && reader->sampleRate == source.rate
        && (int)reader->numChannels == source.channels, "Original audio changed during sample rendering");
    auto audio = readAudio(*reader, {0, source.frames});
    Splices splices;
    for (size_t i = 0; i < steps.size(); ++i) {
        auto& step = steps[i];
        step.result = var();
        if (!step.enabled) continue;
        const auto range = mappedRange(step, splices);
        const auto before = audio.getNumSamples();
        auto changes = stepSplices(step, range, before);
        applyStep(audio, source.rate, step, range, changes, scratch, [&](double amount) {
            if (progress) progress(.1 + .75 * (i + amount) / steps.size());
        });
        if (step.op == "plugin") changes = stepSplices(step, range, before);
        splices.insert(splices.end(), changes.begin(), changes.end());
        if (progress) progress(.1 + .75 * (i + 1) / steps.size());
    }
    return audio;
}

String digest(const File& file) {
    const auto stream = file.createInputStream();
    require(stream != nullptr, "Cannot open sample source: " + file.getFullPathName());
    return SHA256(*stream).toHexString();
}

File resolve(const File& folder, const var& value) {
    return value.toString().isNotEmpty() ? folder.getChildFile(value.toString()) : File();
}

Steps readStoredSteps(const ValueTree& state, const File& folder) {
    Steps result;
    for (const auto& step : state) if (step.hasType(stepType)) {
        auto params = JSON::parse(step["params"].toString());
        require(params.isObject(), "Invalid stored sample edit");
        const int first = step["start"], last = step["end"], pasted = step["pasteFrames"];
        require(result.size() < 128 && first >= 0 && last >= first && last <= maxFrames && pasted >= 0 && pasted <= maxFrames,
            "Invalid stored sample range");
        result.push_back({step["id"].toString(), step["op"].toString(), {first, last},
            params, (bool)step["enabled"], resolve(folder, step[pasteProperty]), pasted,
            JSON::parse(step["result"].toString()), {}, step["deviceName"].toString()});
    }
    return result;
}
}

double Splice::map(double position, bool right) const {
    if (position < start) return position;
    if (removed == 0 && position == start) return position + (right ? inserted : 0);
    if (position >= start + removed) return position + inserted - removed;
    return start + (position - start) * inserted / removed;
}

double mapPosition(const Splices& splices, double position, bool right) {
    for (const auto& splice : splices) position = splice.map(position, right);
    return position;
}

Splices inverse(const Splices& splices) {
    Splices result;
    for (auto it = splices.rbegin(); it != splices.rend(); ++it)
        result.push_back({it->start, it->inserted, it->removed});
    return result;
}

std::unique_ptr<AudioFormatReader> readerFor(const File& file) {
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
    require(reader && reader->sampleRate > 0 && reader->lengthInSamples > 0
        && reader->numChannels >= 1 && reader->numChannels <= 2, "Readable mono or stereo sample audio is required");
    return reader;
}

Source inspect(const File& file) {
    const auto reader = readerFor(file);
    return {file, reader->sampleRate, frameCount(reader->lengthInSamples), (int)reader->numChannels};
}

Range readRange(const var& p, int frames) {
    return {integerField(p, "start", 0, frames), integerField(p, "end", 0, frames)};
}

Range originalRange(Range rendered, int originalFrames, const Splices& splices) {
    require(rendered.end >= rendered.start, "Sample range end must follow its start");
    const auto reversed = inverse(splices);
    const auto boundary = [&](int frame, bool right) {
        const auto forward = [&](int original) { return std::llround(mapPosition(splices, original, right)); };
        const auto nearest = (int)std::clamp(std::llround(mapPosition(reversed, frame, right)), 0LL, (long long)originalFrames);
        if (forward(nearest) == frame) return nearest;

        // Rounding can also make a neighboring original boundary represent this frame.
        int first = 0, last = originalFrames;
        while (first < last) {
            const int middle = first + (last - first) / 2;
            if (forward(middle) < frame) first = middle + 1;
            else last = middle;
        }
        if (forward(first) != frame) throw RangeUnmappable();
        return first;
    };
    const int start = boundary(rendered.start, true);
    return {start, rendered.length() == 0 ? start : boundary(rendered.end, false)};
}

Step readStep(String id, String op, Range range, const var& p, File pasteFile, double rate) {
    require(p.isObject(), "Sample edit params must be an object");
    require(range.end >= range.start, "Sample range end must follow its start");
    require(range.length() > 0 || op == "paste" || op == "insert_silence", "Choose a nonempty sample selection");
    var params = object({});
    int pasted = 0;
    if (op == "gain") params = object({{"db", numberField(p, "db", -120, 48)}});
    else if (op == "normalize") {
        const auto mode = p.hasProperty("mode") ? stringField(p, "mode") : String("peak");
        require(mode == "peak" || mode == "lufs", "Normalize mode must be peak or lufs");
        if (mode == "lufs") {
            require(!p.hasProperty("targetDb"), "Use targetLufs for LUFS normalization");
            params = object({{"mode", "lufs"}, {"targetLufs", numberField(p, "targetLufs", -70, 0)}});
            if (p.hasProperty("truePeakDb"))
                params.getDynamicObject()->setProperty("truePeakDb", numberField(p, "truePeakDb", -120, 0));
        } else {
            require(!p.hasProperty("targetLufs") && !p.hasProperty("truePeakDb"), "LUFS options require mode:lufs");
            params = object({{"targetDb", numberField(p, "targetDb", -100, 0)}});
        }
    }
    else if (op == "fade_in" || op == "fade_out") {
        const auto curve = p.hasProperty("curve") ? stringField(p, "curve") : String("linear");
        fadeCurve(curve);
        params = object({{"curve", curve}});
    } else if (op == "insert_silence") params = object({{"samples", integerField(p, "samples", 1, maxFrames)}});
    else if (op == "paste") {
        const auto source = inspect(pasteFile);
        const auto first = integerField(p, "sourceStart", 0, source.frames - 1);
        const auto end = integerField(p, "sourceEnd", first + 1, source.frames);
        const auto mode = p.hasProperty("mode") ? stringField(p, "mode") : String("insert");
        require(mode == "insert" || mode == "overwrite", "Paste mode must be insert or overwrite");
        pasted = frameCount(std::max<int64>(1, std::llround((end - first) * rate / source.rate)));
        params = object({{"sourceStart", first}, {"sourceEnd", end}, {"mode", mode}});
        if (p["sourceSpace"].toString() == "render")
            params.getDynamicObject()->setProperty("sourceSpace", "render");
    } else if (op == "pitch_shift") {
        params = object({{"semitones", p.hasProperty("semitones") ? numberField(p, "semitones", -24, 24) : 0.0},
            {"cents", p.hasProperty("cents") ? numberField(p, "cents", -100, 100) : 0.0}});
    } else if (op == "time_stretch") params = object({{"ratio", numberField(p, "ratio", .25, 4)}});
    else if (op == "plugin") params = offlinePluginParams(p);
    else require(op == "silence" || op == "reverse" || op == "invert" || op == "dc_remove"
        || op == "delete" || op == "crop", "Unknown sample edit operation");
    return {id, op, range, params, true, pasteFile, pasted};
}

var describeStep(const Step& step) {
    auto item = object({{"id", step.id}, {"op", step.op}, {"start", step.range.start}, {"end", step.range.end},
        {"params", step.params}, {"enabled", step.enabled}});
    if (step.result.isObject()) item.getDynamicObject()->setProperty("result", step.result);
    if (step.deviceName.isNotEmpty()) item.getDynamicObject()->setProperty("deviceName", step.deviceName);
    return item;
}

Splices plan(const Steps& steps, int frames) {
    Splices result;
    for (const auto& step : steps) if (step.enabled) {
        const auto range = mappedRange(step, result);
        require(range.start >= 0 && range.end <= frames, "Stored sample edit exceeds its source");
        const auto changes = stepSplices(step, range, frames);
        frames = outputFrames(frames, changes);
        result.insert(result.end(), changes.begin(), changes.end());
    }
    return result;
}

int outputFrames(int frames, const Splices& changes) {
    for (const auto& change : changes) frames = frameCount((int64)frames + change.inserted - change.removed);
    return frames;
}

File originalFile(const te::WaveAudioClip& clip) {
    const auto source = clip.state.getChildWithName(stackType)[sourceProperty].toString();
    return source.isEmpty() ? clip.getOriginalFile() : te::SourceFileReference::findFileFromString(clip.edit, source);
}

Steps readStack(const ValueTree& state, const te::Edit& edit) {
    const auto current = edit.editFileRetriever ? edit.editFileRetriever() : File();
    return readStoredSteps(state, current.getParentDirectory());
}

String mediaPath(const File& file, const File& folder) {
    return file.isAChildOf(folder) ? file.getRelativePathFrom(folder).replaceCharacter('\\', '/') : file.getFullPathName();
}

File renderMetadataFile(const File& audio, const Steps& steps) {
    return std::any_of(steps.begin(), steps.end(), needsDiagnostics) ? audio.withFileExtension(".json") : File();
}

File cachedRender(const Source& source, Steps& steps, const File& folder, const Progress& progress) {
    if (std::none_of(steps.begin(), steps.end(), [](const auto& step) { return step.enabled; })) return source.file;
    auto key = "sample-editor-v1:" + digest(source.file);
    for (const auto& step : steps) if (step.enabled) {
        key += ":" + step.op + ":" + String(step.range.start) + ":" + String(step.range.end) + ":" + JSON::toString(step.params, true);
        if (step.pasteFile != File()) key += ":" + digest(step.pasteFile);
        if (step.plugin) {
            key += ":" + step.plugin->version + ":" + String(step.plugin->lastFileModTime.toMilliseconds());
            const File module(step.plugin->fileOrIdentifier);
            key += ":" + String(module.getLastModificationTime().toMilliseconds());
        }
    }
    const auto utf8 = key.toRawUTF8();
    const auto filename = SHA256(utf8, key.getNumBytesAsUTF8()).toHexString() + ".wav";
    const auto output = folder.getChildFile(filename);
    const auto metadata = renderMetadataFile(output, steps);
    if (output.existsAsFile() && (metadata == File() || metadata.existsAsFile())) {
        if (metadata != File()) {
            const auto saved = JSON::parse(metadata);
            const auto* results = saved.getArray();
            require(results != nullptr, "Invalid cached sample diagnostics");
            int i = 0;
            for (auto& step : steps) {
                step.result = var();
                if (needsDiagnostics(step)) {
                    require(i < results->size() && (*results)[i].isObject(), "Missing cached sample diagnostics");
                    step.result = (*results)[i++];
                }
            }
            require(i == results->size(), "Unexpected cached sample diagnostics");
        }
        const auto frames = outputFrames(source.frames, plan(steps, source.frames));
        const auto cached = inspect(output);
        require(cached.rate == source.rate && cached.channels == source.channels
            && cached.frames == frames, "Sample cache has unexpected audio metadata");
        return output;
    }
    if (progress) progress(.1);
    const auto audio = render(source, steps, folder, progress);
    require(audio.getNumSamples() == outputFrames(source.frames, plan(steps, source.frames)), "Unexpected rendered sample length");
    writeWav(output, audio, source.rate);
    if (metadata != File()) {
        Array<var> results;
        for (const auto& step : steps) if (needsDiagnostics(step)) results.add(step.result);
        require(metadata.replaceWithText(JSON::toString(results, true)), "Cannot write sample render diagnostics");
    }
    if (progress) progress(.99);
    return output;
}

void rebuildMissing(const ValueTree& state, const File& folder, te::Engine& engine) {
    const auto visit = [&](const auto& self, ValueTree item) -> void {
        const auto stack = item.getChildWithName(stackType);
        const auto output = resolve(folder, stack[cacheProperty]);
        const auto metadata = resolve(folder, stack["AFM_SAMPLE_META"]);
        if (output.isAChildOf(folder.getChildFile("media/edits"))
            && (!output.existsAsFile() || (metadata != File() && !metadata.existsAsFile()))) {
            try {
                const auto source = inspect(resolve(folder, stack[sourceProperty]));
                auto steps = readStoredSteps(stack, folder);
                for (auto& step : steps) resolveOfflinePlugin(step, engine);
                cachedRender(source, steps, output.getParentDirectory());
            } catch (const std::exception&) {
                // The saved stack survives. sample.get reports an unavailable rendered file.
            }
        }
        for (auto child : item) self(self, child);
    };
    visit(visit, state);
}

AudioSelection preview(const Source& source, const File& currentFile, const Steps& current, Step& step,
                       const File& scratch, const Progress& progress) {
    const auto previous = plan(current, source.frames);
    const auto range = mappedRange(step, previous);
    const auto frames = outputFrames(source.frames, previous);
    auto reader = readerFor(currentFile);
    require(reader->lengthInSamples == frames && reader->sampleRate == source.rate
        && (int)reader->numChannels == source.channels, "Current sample render is unavailable");
    auto full = readAudio(*reader, {0, frames});
    auto changes = stepSplices(step, range, frames);
    applyStep(full, source.rate, step, range, changes, scratch, progress);
    if (step.op == "plugin") changes = stepSplices(step, range, frames);
    const auto before = std::max(0, (int)std::llround(range.start - source.rate * .5));
    const auto after = std::min(frames, (int)std::llround(range.end + (int)step.result["tailFrames"] + source.rate * .5));
    const auto first = (int)std::llround(mapPosition(changes, before));
    const auto last = (int)std::llround(mapPosition(changes, after, true));
    require(last > first, "Preview selection has no audible frames");
    AudioBuffer<float> section(source.channels, last - first);
    for (int c = 0; c < source.channels; ++c) section.copyFrom(c, 0, full, c, first, last - first);
    return {std::move(section), source.rate};
}

AudioBuffer<float> readAudio(AudioFormatReader& reader, Range range) {
    require(range.start >= 0 && range.end <= reader.lengthInSamples && range.length() > 0, "Invalid sample audio range");
    AudioBuffer<float> audio((int)reader.numChannels, range.length());
    require(reader.read(&audio, 0, range.length(), range.start, true, true), "Could not decode sample audio");
    for (int c = 0; c < audio.getNumChannels(); ++c) {
        auto* data = audio.getWritePointer(c);
        for (int i = 0; i < range.length(); ++i) if (!std::isfinite(data[i])) data[i] = 0;
    }
    return audio;
}

void writeWav(const File& file, const AudioBuffer<float>& audio, double rate) {
    for (int channel = 0; channel < audio.getNumChannels(); ++channel) {
        const auto* samples = audio.getReadPointer(channel);
        require(std::all_of(samples, samples + audio.getNumSamples(), [](float v) { return std::isfinite(v); }),
            "Sample processing generated a non-finite result");
    }
    require(file.getParentDirectory().createDirectory().wasOk(), "Cannot create sample media directory");
    TemporaryFile temporary(file);
    auto stream = temporary.getFile().createOutputStream();
    WavAudioFormat format;
    require(stream != nullptr, "Cannot open sample WAV for writing");
    std::unique_ptr<OutputStream> output(std::move(stream));
    const auto options = AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(audio.getNumChannels())
        .withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = format.createWriterFor(output, options);
    require(writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) && writer->flush(),
        "Could not write sample WAV");
    writer.reset();
    require(temporary.overwriteTargetFileWithTemporary(), "Cannot publish sample WAV");
}

File freezePasteSource(AudioFormatReader& reader, Range range, const File& project) {
    const auto audio = readAudio(reader, range);
    MemoryOutputStream content;
    content.writeDouble(reader.sampleRate);
    content.writeInt(audio.getNumChannels());
    content.writeInt(audio.getNumSamples());
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        content << SHA256(audio.getReadPointer(ch), sizeof(float) * (size_t)range.length()).toHexString();
    const auto hash = SHA256(content.getData(), content.getDataSize()).toHexString();
    const auto file = project.getChildFile("media/sample-paste").getChildFile(hash + ".wav");
    if (!file.existsAsFile()) writeWav(file, audio, reader.sampleRate);
    return file;
}

var measureSelection(AudioFormatReader& reader, Range range) {
    require(range.length() > 0, "Choose a nonempty sample selection");
    SelectionLoudness meter(reader.sampleRate);
    std::array<double, 2> sums{};
    double peak = 0, energy = 0;
    for (int frame = range.start; frame < range.end; frame += blockSize) {
        const auto audio = readAudio(reader, {frame, std::min(frame + blockSize, range.end)});
        for (int c = 0; c < audio.getNumChannels(); ++c) {
            const auto* data = audio.getReadPointer(c);
            for (int i = 0; i < audio.getNumSamples(); ++i) {
                const double value = data[i];
                peak = std::max(peak, std::abs(value));
                energy += value * value;
                sums[(size_t)c] += value;
            }
        }
        meter.process(audio, 0, audio.getNumSamples());
    }
    const auto loudness = meter.finish();
    Array<var> dc;
    for (unsigned c = 0; c < reader.numChannels; ++c) dc.add(sums[c] / range.length());
    const auto rms = std::sqrt(energy / (reader.numChannels * (double)range.length()));
    return object({{"peak", peak}, {"peakDb", db(peak)}, {"truePeakDb", loudness.truePeak},
        {"rms", rms}, {"rmsDb", db(rms)}, {"integratedLufs", loudness.integrated}, {"dcOffset", dc}});
}

var exportSelection(AudioFormatReader& reader, Range range, const File& file, const AudioExportFormat& format) {
    require(range.length() > 0 && file.hasFileExtension(format.name), "Choose a nonempty selection and an output path matching the format");
    requireExportSpace(file, range.length() / reader.sampleRate, format, 1);
    require(file.getParentDirectory().createDirectory().wasOk(), "Cannot create sample export directory");
    const auto staging = file.getSiblingFile(".afm-sample-" + Uuid().toString() + "." + format.name);
    const auto wav = staging.withFileExtension(".source.wav");
    const ScopeGuard clean([&] { wav.deleteFile(); staging.deleteFile(); exportStage(staging).deleteFile(); });
    const auto selectedFrames = frameCount(std::llround((double)range.length() * format.sampleRate / reader.sampleRate));
    auto audio = readAudio(reader, range);
    if (format.sampleRate != reader.sampleRate || (format.name == "mp3" && reader.numChannels == 1)) {
        audio = convertRate(audio, reader.sampleRate, format.sampleRate, selectedFrames,
            format.name == "mp3" ? 2 : (int)reader.numChannels);
    }
    writeWav(wav, audio, format.sampleRate);
    auto source = readerFor(wav);
    auto result = object({{"format", format.name}, {"sampleRate", format.sampleRate}, {"frames", selectedFrames}});
    encodeExport(*source, staging, format, *result.getDynamicObject());
    for (int suffix = 1; ; ++suffix) {
        const auto candidate = suffix == 1 ? file : file.getSiblingFile(file.getFileNameWithoutExtension()
            + " (" + String(suffix) + ")" + file.getFileExtension());
        if (candidate.exists()) continue;
       #if JUCE_WINDOWS
        const auto published = MoveFileW(staging.getFullPathName().toWideCharPointer(), candidate.getFullPathName().toWideCharPointer());
        if (!published) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS || candidate.exists()) continue;
        }
       #else
        std::error_code error;
        std::filesystem::create_hard_link(staging.getFullPathName().toRawUTF8(), candidate.getFullPathName().toRawUTF8(), error);
        if (error == std::errc::file_exists) continue;
        const bool published = !error;
       #endif
        require(published, "Cannot publish sample selection export");
        result.getDynamicObject()->setProperty("path", candidate.getFullPathName());
        return result;
    }
}

var peaks(AudioFormatReader& reader, Range range, int width, int channel) {
    require(range.length() > 0, "Choose a nonempty waveform range");
    width = std::min(width, range.length());
    const auto firstChannel = channel < 0 ? 0 : channel;
    const auto lastChannel = channel < 0 ? (int)reader.numChannels - 1 : channel;
    const auto edge = [&](int i) { return range.start + (int)((int64)range.length() * i / width); };
    AudioBuffer<float> block((int)reader.numChannels, blockSize);
    int blockFirst = 0, blockEnd = 0;
    int frame = range.start;
    Array<var> values;
    const bool samples = width == range.length();
    const auto selectedChannels = lastChannel - firstChannel + 1;
    values.ensureStorageAllocated(width * (samples ? selectedChannels : 2));
    for (int i = 0; i < width; ++i) {
        const auto end = edge(i + 1);
        float low = std::numeric_limits<float>::infinity(), high = -low;
        while (frame < end) {
            if (frame >= blockEnd) {
                blockFirst = frame;
                blockEnd = std::min(frame + blockSize, range.end);
                require(reader.read(&block, 0, blockEnd - blockFirst, blockFirst, true, true), "Cannot decode sample waveform");
            }
            const auto stop = std::min(end, blockEnd);
            for (int c = firstChannel; c <= lastChannel; ++c) {
                const auto* data = block.getReadPointer(c);
                for (int f = frame - blockFirst; f < stop - blockFirst; ++f) {
                    const auto value = std::isfinite(data[f]) ? data[f] : 0.0f;
                    if (samples) values.add(value);
                    else {
                        low = std::min(low, value);
                        high = std::max(high, value);
                    }
                }
            }
            frame = stop;
        }
        if (!samples) { values.add(low); values.add(high); }
    }
    return object({{"mode", samples ? "samples" : "peaks"}, {"values", values}, {"width", width},
        {"startSample", range.start}, {"endSample", range.end}, {"sampleRate", reader.sampleRate},
        {"channels", (int)reader.numChannels}, {"valueChannels", samples ? selectedChannels : 1}});
}

var zeroCrossing(AudioFormatReader& reader, int frame, const String& direction) {
    require(direction == "nearest" || direction == "forward" || direction == "backward", "Unknown zero-crossing direction");
    const auto frames = (int)reader.lengthInSamples;
    const auto find = [&](int sign) {
        int first = sign > 0 ? std::max(1, frame) : std::min(frames - 1, frame);
        while (first > 0 && first < frames) {
            const int lo = sign > 0 ? first - 1 : std::max(0, first - blockSize);
            const int hi = sign > 0 ? std::min(frames, first + blockSize) : first + 1;
            const auto audio = readAudio(reader, {lo, hi});
            const auto mono = [&](int at) {
                return audio.getSample(0, at) + audio.getSample(audio.getNumChannels() - 1, at);
            };
            for (int at = first - lo; at > 0 && at < hi - lo; at += sign) {
                const float left = mono(at - 1), right = mono(at);
                if ((left <= 0 && right >= 0) || (left >= 0 && right <= 0)) return at + lo;
            }
            first = sign > 0 ? hi : lo;
        }
        return -1;
    };
    const int before = direction == "forward" ? -1 : find(-1);
    const int after = direction == "backward" ? -1 : find(1);
    const int found = before < 0 ? after : after < 0 || frame - before <= after - frame ? before : after;
    return object({{"sample", found >= 0 ? var(found) : var()}, {"found", found >= 0}});
}
}
