#include "AudioTransients.h"
#include "Commands.h"
#include <array>
#include <atomic>

namespace afm {
using namespace juce;
namespace {
using Bands = std::array<double, 3>;
constexpr size_t resultLimit = 512;
constexpr int lookAhead = 4, lookBack = 18;

struct Onset {
    int64 frame;
    double strength;
};

struct Novelty {
    double strength, baseline, attack;
    size_t band;
};

Novelty risingEnergy(const std::vector<Bands>& sums, size_t bin) {
    const auto last = sums.size() - 1;
    const auto begin = bin > lookBack ? bin - lookBack : 0;
    const auto pastEnd = bin > 2 ? bin - 2 : 0;
    const auto future = std::min(last, bin + lookAhead);
    Novelty best{};
    for (size_t band = 0; band < 3; ++band) {
        const auto past = std::sqrt(std::max(0.0, (sums[pastEnd][band] - sums[begin][band]) / lookBack));
        const auto attack = std::sqrt(std::max(0.0, (sums[future][band] - sums[bin][band]) / (future - bin)));
        // The low band needs extra contrast so a bass waveform's cycles do
        // not each look like a new attack.
        const auto rise = attack - past * (band == 0 ? 1.65 : 1.42);
        if (rise > best.strength) best = {rise, past, attack, band};
    }
    return best;
}
}

struct TransientAnalysis::Run {
    File file;
    int64 size, modified, first, end;
    double rate;
    std::atomic<bool> ready{false}, cancelled{false};
    std::atomic<int> progress{0};
    std::vector<Onset> peaks;
    String error;

    Run(const File& f, int64 a, int64 b, double sampleRate)
        : file(f), size(f.getSize()), modified(f.getLastModificationTime().toMilliseconds()), first(a), end(b), rate(sampleRate) {}

    bool sameSource(const File& f, int64 a, int64 b, double sampleRate) const {
        return file == f && first == a && end == b && rate == sampleRate && matchesFile();
    }
    bool matchesFile() const {
        return file.existsAsFile() && size == file.getSize() && modified == file.getLastModificationTime().toMilliseconds();
    }

    void analyze() {
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
        require(reader && reader->sampleRate == rate && reader->numChannels > 0 && reader->numChannels <= 8 && end <= reader->lengthInSamples,
            "Cannot decode this source for transient detection");
        const auto channels = (int)reader->numChannels;
        const int hop = std::max(1, (int)std::llround(rate * .002));
        const auto start = std::max<int64>(0, first - lookBack * hop);
        const auto stop = std::min<int64>(reader->lengthInSamples, end + lookAhead * hop);
        AudioBuffer<float> buffer(channels, hop * 128);
        const auto pole = [this](double hz) { return -std::expm1(-MathConstants<double>::twoPi * hz / rate); };
        const double lowAlpha = pole(180), middleAlpha = pole(2300);
        std::array<double, 8> low{}, middle{};
        std::vector<Bands> bins;
        bins.reserve((size_t)((stop - start + hop - 1) / hop));
        for (auto frame = start; frame < stop; frame += buffer.getNumSamples()) {
            if (cancelled.load(std::memory_order_relaxed)) return;
            const int count = (int)std::min<int64>(buffer.getNumSamples(), stop - frame);
            require(reader->read(&buffer, 0, count, frame, true, true), "Could not read the transient analysis range");
            for (int i = 0; i < count; i += hop) {
                const auto n = std::min(hop, count - i);
                Bands energy{};
                for (int ch = 0; ch < channels; ++ch) {
                    const auto* samples = buffer.getReadPointer(ch, i);
                    Bands channel{};
                    auto l = low[(size_t)ch], m = middle[(size_t)ch];
                    for (int j = 0; j < n; ++j) {
                        const double x = std::isfinite(samples[j]) ? std::clamp((double)samples[j], -16.0, 16.0) : 0.0;
                        l += lowAlpha * (x - l);
                        m += middleAlpha * (x - m);
                        channel[0] += l * l;
                        channel[1] += (m - l) * (m - l);
                        channel[2] += (x - m) * (x - m);
                    }
                    low[(size_t)ch] = l;
                    middle[(size_t)ch] = m;
                    for (size_t band = 0; band < 3; ++band) energy[band] = std::max(energy[band], channel[band] / n);
                }
                bins.push_back(energy);
            }
            progress.store((int)(90 * (frame + count - start) / (stop - start)), std::memory_order_relaxed);
        }
        std::vector<Bands> sums(bins.size() + 1);
        for (size_t bin = 0; bin < bins.size(); ++bin)
            for (size_t band = 0; band < 3; ++band) sums[bin + 1][band] = sums[bin][band] + bins[bin][band];

        Novelty previous{}, current = risingEnergy(sums, 0);
        for (size_t bin = 0; bin < bins.size(); ++bin) {
            if ((bin & 1023) == 0 && cancelled.load(std::memory_order_relaxed)) return;
            const auto next = bin + 1 < bins.size() ? risingEnergy(sums, bin + 1) : Novelty{};
            if (current.strength > 0.00015 && current.strength >= previous.strength && current.strength > next.strength) {
                const auto threshold = current.baseline + (current.attack - current.baseline) * .22;
                auto onset = bin;
                const auto last = std::min(bins.size() - 1, bin + lookAhead - 1);
                while (onset < last && bins[onset][current.band] < threshold * threshold) ++onset;
                const auto sample = start + (int64)onset * hop;
                if (sample >= first && sample < end) peaks.push_back({sample, current.strength});
            }
            previous = current;
            current = next;
        }
        require(matchesFile(), "Audio source changed during transient detection");
        std::sort(peaks.begin(), peaks.end(), [](const Onset& a, const Onset& b) {
            return a.strength == b.strength ? a.frame < b.frame : a.strength > b.strength;
        });
    }
    var snapshot(double sensitivity, double gapMs) const;
};

TransientAnalysis::TransientAnalysis() = default;
TransientAnalysis::~TransientAnalysis() {
    for (auto& run : runs) run->cancelled.store(true, std::memory_order_relaxed);
}

var TransientAnalysis::inspect(const File& file, double rate, int64 first, int64 end, double sensitivity, double gapMs) {
    auto found = std::find_if(runs.begin(), runs.end(), [&](const auto& run) { return run->sameSource(file, first, end, rate); });
    std::shared_ptr<Run> run;
    if (found != runs.end()) {
        run = *found;
        runs.erase(found);
        runs.push_back(run);
    } else {
        if (runs.size() >= 4) {
            auto finished = std::find_if(runs.begin(), runs.end(), [](const auto& item) { return item->ready.load(std::memory_order_acquire); });
            if (finished == runs.end()) return object({{"status", "queued"}});
            runs.erase(finished);
        }
        run = std::make_shared<Run>(file, first, end, rate);
        runs.push_back(run);
        worker.addJob([run] {
            try { run->analyze(); }
            catch (const std::exception& e) { run->error = e.what(); }
            run->ready.store(true, std::memory_order_release);
        });
    }
    if (!run->ready.load(std::memory_order_acquire))
        return object({{"status", "analyzing"}, {"progress", run->progress.load(std::memory_order_relaxed)}});
    require(run->error.isEmpty(), run->error);
    return run->snapshot(sensitivity, gapMs);
}

var TransientAnalysis::inspectBlocking(const File& file, double rate, int64 first, int64 end, double sensitivity, double gapMs) {
    jassert(!MessageManager::getInstance()->isThisTheMessageThread());
    Run run(file, first, end, rate);
    run.analyze();
    return run.snapshot(sensitivity, gapMs);
}

var TransientAnalysis::Run::snapshot(double sensitivity, double gapMs) const {
    const auto strongest = peaks.empty() ? 0.0 : peaks.front().strength;
    const auto threshold = std::max(0.00015, strongest * (.52 * std::pow(.055, sensitivity)));
    const auto gap = (int64)std::llround(rate * gapMs / 1000.0);
    std::map<int64, double> selected;
    bool limited = false;
    for (const auto& peak : peaks) {
        if (peak.strength < threshold) break;
        const auto next = selected.lower_bound(peak.frame);
        if ((next != selected.end() && next->first - peak.frame < gap)
            || (next != selected.begin() && peak.frame - std::prev(next)->first < gap)) continue;
        if (selected.size() >= resultLimit) { limited = true; break; }
        selected.emplace(peak.frame, peak.strength / strongest);
    }
    Array<var> markers;
    for (const auto& [frame, strength] : selected)
        markers.add(object({{"sourceSeconds", frame / rate}, {"strength", strength}}));
    return object({{"status", "ready"}, {"markers", markers}, {"limited", limited}});
}
}
