#include "Commands.h"
#include "Warp.h"
#include <limits>

namespace afm {
using namespace juce;
var Session::audioPeaks(const var& p) {
    const auto id = stringField(p, "clipId");
    auto* cell = sceneClip(id);
    auto* c = dynamic_cast<te::AudioClipBase*>(cell ? cell : clip(id));
    require(c != nullptr, "Audio clip required");
    const auto processedPeaks = [&](const File& file, double from, double speed, const std::vector<double>& edges,
                                    const String& key, std::optional<te::TimeRange> range = {}) {
        return filePeaks(c->getIsReversed() ? c->getOriginalFile() : file, from, speed, edges, key, range,
            c->state.getProperty("AFM_CHANNELS", "stereo").toString(), c->getIsReversed(), (bool)c->state["AFM_POLARITY"]);
    };
    const int points = integerField(p, "points", 16, 4096);
    const auto position = c->getPosition();
    const auto length = position.getLength().inSeconds();
    const auto offset = position.offset.inSeconds();
    require(length > 0, "Audio clip is empty");
    const auto startBeat = timeBeat(*edit, position.getStart());
    const auto beats = timeBeat(*edit, position.getEnd()) - startBeat;
    std::vector<double> edges((size_t)points + 1);
    if (p.hasProperty("view")) {
        require(p["view"].toString() == "source" && !p.hasProperty("takeId"), "Choose the clip's source view or a take");
        const auto* wave = dynamic_cast<const te::WaveAudioClip*>(c);
        require(wave && !wave->hasAnyTakes() && !takeStack(*c).isValid(), "Source view needs an individual audio clip");
        const auto source = c->getCurrentSourceFile();
        const auto duration = te::AudioFile(engine, source).getLength();
        require(duration > 0, "Audio source is unavailable");
        const auto from = p.hasProperty("startSeconds") ? numberField(p, "startSeconds", 0, duration) : 0.0;
        const auto end = p.hasProperty("endSeconds") ? numberField(p, "endSeconds", from, duration) : duration;
        require(end > from, "Choose a nonempty source waveform range");
        for (int i = 0; i <= points; ++i) edges[(size_t)i] = (end - from) * i / points;
        return processedPeaks(source, from, 1, edges, {});
    }
    if (const auto state = warpState(*c); state.isValid()) {
        require(!p.hasProperty("takeId"), "This clip has no take stack");
        const auto anchors = readWarp(state);
        require(anchors.size() >= 2, "Warp map is unavailable");
        const auto offsetBeats = c->getOffsetInBeats().inBeats();
        for (int i = 0; i <= points; ++i)
            edges[(size_t)i] = warpSourceAtBeat(anchors, offsetBeats + beats * i / points);
        const auto key = state["version"].toString() + ":" + String(offsetBeats, 12) + ":" + String(beats, 12);
        return processedPeaks(c->getCurrentSourceFile(), 0, 1, edges, key);
    }
    const auto& sequence = edit->tempoSequence;
    const bool variableTempo = sequence.getNumTempos() > 1;
    const auto gridKey = variableTempo
        ? String((int64)sequence.getInternalSequence().hash()) + ":" + String(startBeat, 12) : String();
    for (int i = 1; i < points; ++i)
        edges[(size_t)i] = variableTempo
            ? (beatTime(*edit, startBeat + beats * i / points) - position.getStart()).inSeconds()
            : length * i / points;
    edges.back() = length;
    if (auto stack = takeStack(*c); stack.isValid()) {
        auto forTake = [&](int id) -> var {
            for (const auto& take : stack) if (take.hasType("AFM_TAKE") && (int)take["takeId"] == id) {
                const auto file = takeFile(*edit, take);
                const double sourceOffset = take["offset"];
                const auto valid = te::TimeRange(te::TimePosition::fromSeconds(sourceOffset + (double)take["start"]),
                    te::TimePosition::fromSeconds(sourceOffset + (double)take["length"]));
                if (file.existsAsFile()) return processedPeaks(file, sourceOffset + offset, 1.0, edges, gridKey, valid);
            }
            return {};
        };
        if (p.hasProperty("takeId")) {
            auto result = forTake(integerField(p, "takeId", 1, maxAudioTakes));
            require(result.isObject(), "Take audio is unavailable");
            return result;
        }
        // The main preview follows the chosen takes. The playback graph
        // applies the crossfades and the clip's outer gain/fades.
        std::map<int, var> lanes;
        Array<var> preview;
        preview.insertMultiple(0, 0.0f, points * 2);
        const auto bin = [&](double source) {
            if (source <= offset) return 0.0;
            if (source >= offset + length) return (double)points;
            if (!variableTempo) return (source - offset) / length * points;
            const auto time = position.getStart() + te::TimeDuration::fromSeconds(source - offset);
            return (timeBeat(*edit, time) - startBeat) / beats * points;
        };
        for (const auto& section : stack) if (section.hasType("AFM_COMP_SECTION")) {
            const auto start = jlimit(0, points, (int)std::floor(bin((double)section["start"])));
            const auto end = jlimit(0, points, (int)std::ceil(bin((double)section["end"])));
            if (end <= start) continue;
            const auto id = (int)section["takeId"];
            if (!lanes.contains(id)) lanes.emplace(id, forTake(id));
            if (const auto* peaks = lanes.at(id)["peaks"].getArray())
                for (int i = start * 2; i < end * 2; ++i) preview.set(i, peaks->getUnchecked(i));
        }
        return object({{"channels", 1}, {"peaks", preview}});
    }
    require(!p.hasProperty("takeId"), "This clip has no take stack");
    const auto speed = c->getSpeedRatio();
    return processedPeaks(c->getCurrentSourceFile(), offset * speed, speed, edges, gridKey);
}

var Session::filePeaks(const File& file, double fromSeconds, double speed, const std::vector<double>& edges,
                       const String& gridKey, std::optional<te::TimeRange> sourceRange, const String& channels, bool reversed, bool inverted) {
    require(file.existsAsFile(), "Audio source file not found");
    AudioFormatManager formats; formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
    require(reader != nullptr && reader->sampleRate > 0, "Cannot read audio source");
    const auto transform = [&](AudioBuffer<float>& buffer, int n) {
        for (int i = 0; i < n; ++i) {
            const auto l = buffer.getSample(0, i), r = buffer.getSample(buffer.getNumChannels() > 1 ? 1 : 0, i);
            const auto a = channels == "right" ? r : channels == "mono" ? (l + r) * 0.5f : channels == "swap" ? r : l;
            const auto b = channels == "left" ? l : channels == "mono" ? (l + r) * 0.5f : channels == "swap" ? l : r;
            buffer.setSample(0, i, inverted ? -a : a);
            if (buffer.getNumChannels() > 1) buffer.setSample(1, i, inverted ? -b : b);
        }
    };
    auto key = file.getFullPathName() + ":" + channels + ":" + String((int)inverted);
    if (peakCache.size() >= 8 && peakCache.find(key) == peakCache.end()) peakCache.erase(peakCache.begin());
    auto& cache = peakCache[key];
    const auto modified = file.getLastModificationTime().toMilliseconds();
    constexpr int binSize = 256;
    if (cache.size != file.getSize() || cache.modified != modified || cache.bins.empty()) {
        cache = {};
        cache.size = file.getSize(); cache.modified = modified;
        cache.frames = reader->lengthInSamples; cache.channels = (int)reader->numChannels; cache.sampleRate = reader->sampleRate;
        AudioBuffer<float> buffer(cache.channels, 65536);
        cache.bins.reserve((size_t)((cache.frames + binSize - 1) / binSize));
        for (int64 frame = 0; frame < cache.frames; frame += buffer.getNumSamples()) {
            int n = (int)jmin((int64)buffer.getNumSamples(), cache.frames - frame);
            require(reader->read(&buffer, 0, n, frame, true, true), "Could not decode audio source");
            transform(buffer, n);
            for (int b = 0; b < n; b += binSize) {
                float low = std::numeric_limits<float>::infinity(), high = -low;
                for (int ch = 0; ch < cache.channels; ++ch) for (int i = b; i < jmin(b + binSize, n); ++i) {
                    float v = buffer.getSample(ch, i);
                    if (std::isfinite(v)) { low = jmin(low, v); high = jmax(high, v); }
                }
                cache.bins.emplace_back(low, high);
            }
        }
    }
    const double from = fromSeconds * cache.sampleRate;
    const double framesPerSecond = speed * cache.sampleRate;
    const int points = (int)edges.size() - 1;
    const auto minFrame = sourceRange ? jlimit((int64)0, cache.frames, (int64)std::llround(sourceRange->getStart().inSeconds() * cache.sampleRate)) : 0;
    const auto maxFrame = sourceRange ? jlimit(minFrame, cache.frames, (int64)std::llround(sourceRange->getEnd().inSeconds() * cache.sampleRate)) : cache.frames;
    auto rangeKey = String(from, 9) + ":" + String(edges.back(), 12) + ":" + String(speed, 12) + ":"
        + String((int)reversed) + ":" + String(points) + ":" + String(minFrame) + ":" + String(maxFrame) + ":" + gridKey;
    if (auto found = cache.ranges.find(rangeKey); found != cache.ranges.end()) return found->second;
    Array<var> peaks;
    peaks.ensureStorageAllocated(points * 2);
    AudioBuffer<float> edge(cache.channels, binSize);
    for (int point = 0; point < points; ++point) {
        auto first = (int64)std::floor(from + edges[(size_t)point] * framesPerSecond);
        auto last = (int64)std::floor(from + edges[(size_t)point + 1] * framesPerSecond);
        if (last <= first) last = first + 1;
        if (reversed) { const auto saved = first; first = cache.frames - last; last = cache.frames - saved; }
        float low = std::numeric_limits<float>::infinity(), high = -low;
        if (first < minFrame || last > maxFrame) { low = high = 0; }
        first = jlimit(minFrame, maxFrame, first); last = jlimit(minFrame, maxFrame, last);
        for (auto frame = first; frame < last;) {
            if (frame % binSize == 0 && frame + binSize <= last) {
                auto [mn, mx] = cache.bins[(size_t)(frame / binSize)];
                low = jmin(low, mn); high = jmax(high, mx); frame += binSize;
            } else {
                int n = (int)jmin(last - frame, (int64)(binSize - frame % binSize));
                require(reader->read(&edge, 0, n, frame, true, true), "Could not decode waveform edge");
                transform(edge, n);
                for (int ch = 0; ch < cache.channels; ++ch) for (int i = 0; i < n; ++i) {
                    auto v = edge.getSample(ch, i);
                    if (std::isfinite(v)) { low = jmin(low, v); high = jmax(high, v); }
                }
                frame += n;
            }
        }
        peaks.add(std::isfinite(low) ? low : 0.0f); peaks.add(std::isfinite(high) ? high : 0.0f);
    }
    auto result = object({{"channels", 1}, {"peaks", peaks}});
    if (cache.ranges.size() >= 32) cache.ranges.erase(cache.ranges.begin());
    cache.ranges.emplace(rangeKey, result);
    return result;
}
}
