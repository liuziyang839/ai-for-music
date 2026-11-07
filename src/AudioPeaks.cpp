#include "Commands.h"
#include <limits>

namespace afm {
using namespace juce;
var Session::audioPeaks(const var& p) {
    auto* c = dynamic_cast<te::AudioClipBase*>(clip(stringField(p, "clipId")));
    require(c != nullptr, "Audio clip required");
    const int points = integerField(p, "points", 16, 4096);
    auto file = c->getCurrentSourceFile();
    require(file.existsAsFile(), "Audio source file not found");
    AudioFormatManager formats; formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
    require(reader != nullptr && reader->sampleRate > 0, "Cannot read audio source");
    auto key = file.getFullPathName();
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
    const auto position = c->getPosition();
    const double speed = c->getSpeedRatio();
    const double from = position.offset.inSeconds() * cache.sampleRate * speed;
    const double frames = position.getLength().inSeconds() * cache.sampleRate * speed;
    auto rangeKey = String(from, 9) + ":" + String(frames, 9) + ":" + String(points);
    if (auto found = cache.ranges.find(rangeKey); found != cache.ranges.end()) return found->second;
    Array<var> peaks;
    peaks.ensureStorageAllocated(points * 2);
    AudioBuffer<float> edge(cache.channels, binSize);
    for (int point = 0; point < points; ++point) {
        auto first = (int64)std::floor(from + frames * point / points);
        auto last = (int64)std::floor(from + frames * (point + 1) / points);
        if (last <= first) last = first + 1;
        float low = std::numeric_limits<float>::infinity(), high = -low;
        if (first < 0 || last > cache.frames) { low = high = 0; }
        first = jlimit((int64)0, cache.frames, first); last = jlimit((int64)0, cache.frames, last);
        for (auto frame = first; frame < last;) {
            if (frame % binSize == 0 && frame + binSize <= last) {
                auto [mn, mx] = cache.bins[(size_t)(frame / binSize)];
                low = jmin(low, mn); high = jmax(high, mx); frame += binSize;
            } else {
                int n = (int)jmin(last - frame, (int64)(binSize - frame % binSize));
                require(reader->read(&edge, 0, n, frame, true, true), "Could not decode waveform edge");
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
