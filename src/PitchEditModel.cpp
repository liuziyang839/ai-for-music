#include "PitchEditModel.h"
#include <numeric>

namespace afm::pitch {
namespace {
using analysis::record;
using analysis::need;

double centre(const std::vector<CurvePoint>& curve) {
    double sum = 0;
    for (const auto& point : curve) sum += point.baseMidi;
    return curve.empty() ? 60 : sum / curve.size();
}

double refineBoundary(const std::vector<float>& samples, double rate, double boundary, bool start) {
    constexpr double hop = .002;
    const int first = std::max(0, (int)((boundary - .06) / hop));
    const int last = std::min((int)(samples.size() / rate / hop) - 1, (int)((boundary + .06) / hop));
    std::vector<double> energies;
    for (int f = first; f <= last; ++f) {
        double sum = 0;
        const int begin = (int)(f * hop * rate), end = std::min((int)samples.size(), (int)((f + 1) * hop * rate));
        for (int at = begin; at < end; ++at) sum += samples[(size_t)at] * samples[(size_t)at];
        energies.push_back(std::sqrt(sum / std::max(1, end - begin)));
    }
    if (energies.empty()) return boundary;
    const double maximum = *std::max_element(energies.begin(), energies.end());
    if (maximum < .0003 || *std::min_element(energies.begin(), energies.end()) > maximum * .08) return boundary;
    if (start) {
        for (size_t f = 0; f < energies.size(); ++f)
            if (energies[f] > maximum * .08) return (first + f) * hop;
    } else {
        for (int f = (int)energies.size() - 1; f >= 0; --f)
            if (energies[(size_t)f] > maximum * .08) return (first + f + 1) * hop;
    }
    return boundary;
}

std::vector<TimePoint> sliceTime(const Blob& blob, double first, double end) {
    std::vector<TimePoint> time{{first, targetTime(blob, first)}};
    for (const auto& point : blob.time) if (point.source > first && point.source < end) time.push_back(point);
    time.push_back({end, targetTime(blob, end)});
    return time;
}
}

double targetTime(const Blob& blob, double source) {
    auto right = std::upper_bound(blob.time.begin(), blob.time.end(), source,
        [](double value, const TimePoint& point) { return value < point.source; });
    if (right == blob.time.begin()) return right->target;
    if (right == blob.time.end()) return blob.time.back().target;
    const auto& left = *(right - 1);
    return left.target + (source - left.source) * (right->target - left.target) / (right->source - left.source);
}

std::vector<double> targetMidis(const Blob& blob) {
    std::vector<double> result;
    result.reserve(blob.curve.size());
    size_t first = 0, end = 0;
    double sum = 0;
    for (const auto& point : blob.curve) {
        while (end < blob.curve.size() && blob.curve[end].seconds <= point.seconds + .095) sum += blob.curve[end++].baseMidi;
        while (first < end && blob.curve[first].seconds < point.seconds - .095) sum -= blob.curve[first++].baseMidi;
        const double slow = sum / std::max<size_t>(1, end - first);
        result.push_back(blob.centre + blob.transpose + blob.quantizeShift * blob.quantize
            + (slow - blob.centre) * (1 - blob.drift) + (point.baseMidi - slow) * blob.vibrato);
    }
    return result;
}

bool edited(const Blob& blob) {
    if (blob.transpose != 0 || blob.quantize * blob.quantizeShift != 0 || blob.drift != 0
        || blob.vibrato != 1 || blob.formant != 0) return true;
    for (const auto& point : blob.curve) if (point.baseMidi != point.nativeMidi || point.baseFormant != 0) return true;
    for (const auto& point : blob.time) if (point.source != point.target) return true;
    return false;
}

void reset(Blob& blob) {
    blob.transpose = blob.quantize = blob.quantizeShift = blob.drift = blob.formant = 0;
    blob.vibrato = 1;
    blob.preserveFormants = true;
    for (auto& point : blob.curve) { point.baseMidi = point.nativeMidi; point.baseFormant = 0; }
    blob.centre = centre(blob.curve);
    blob.time = {{blob.first, blob.first}, {blob.end, blob.end}};
}

void flatten(Blob& blob) {
    auto curve = blob.curve;
    const auto targets = targetMidis(blob);
    for (size_t i = 0; i < curve.size(); ++i) {
        curve[i].baseMidi = targets[i];
        curve[i].baseFormant += blob.formant + (blob.preserveFormants ? 0 : curve[i].baseMidi - curve[i].nativeMidi);
    }
    blob.curve = std::move(curve);
    blob.centre = centre(blob.curve);
    blob.transpose = blob.quantize = blob.quantizeShift = blob.drift = blob.formant = 0;
    blob.vibrato = 1;
    blob.preserveFormants = true;
}

EditModel detect(const juce::AudioBuffer<float>& input, double rate, const Progress& progress) {
    const auto material = classify(input, rate, progress);
    const auto audio = trackingAudio(input, rate);
    EditModel model;
    model.sampleRate = rate;
    model.duration = input.getNumSamples() / rate;
    model.monophonic = material.monophonic;
    model.harmonicFraction = material.harmonicFraction;
    model.voicedFraction = material.voicedFraction;
    for (size_t at = 0; at < material.frames.size();) {
        const size_t first = at;
        const int note = material.frames[at].note;
        while (at < material.frames.size() && material.frames[at].note == note) ++at;
        if (note < 0 || (at - first) * 220. / 22050 < .065) continue;
        Blob blob;
        blob.id = juce::Uuid().toString();
        blob.first = refineBoundary(audio.samples, audio.rate, material.frames[first].seconds, true);
        blob.end = refineBoundary(audio.samples, audio.rate, std::min(model.duration, at * 220. / 22050), false);
        for (size_t i = first; i < at; ++i) {
            const auto& frame = material.frames[i];
            if (frame.seconds >= blob.first && frame.seconds <= blob.end && frame.probability > .15)
                blob.curve.push_back({frame.seconds, frame.midi, frame.midi, 0});
        }
        if (blob.end <= blob.first || blob.curve.empty()) continue;
        blob.centre = centre(blob.curve);
        blob.time = {{blob.first, blob.first}, {blob.end, blob.end}};
        model.blobs.push_back(std::move(blob));
    }
    if (model.blobs.empty() && !model.monophonic) {
        Blob blob;
        blob.id = juce::Uuid().toString();
        blob.end = model.duration;
        blob.time = {{0, 0}, {model.duration, model.duration}};
        model.blobs.push_back(std::move(blob));
    }
    validate(model);
    return model;
}

juce::var serialize(const EditModel& model) {
    juce::Array<juce::var> blobs;
    for (const auto& blob : model.blobs) {
        juce::Array<juce::var> curve, time;
        for (const auto& point : blob.curve)
            curve.add(record({{"seconds", point.seconds}, {"nativeMidi", point.nativeMidi}, {"baseMidi", point.baseMidi}, {"baseFormant", point.baseFormant}}));
        for (const auto& point : blob.time) time.add(record({{"source", point.source}, {"target", point.target}}));
        blobs.add(record({{"id", blob.id}, {"first", blob.first}, {"end", blob.end}, {"centre", blob.centre},
            {"transpose", blob.transpose}, {"quantize", blob.quantize}, {"quantizeShift", blob.quantizeShift},
            {"drift", blob.drift}, {"vibrato", blob.vibrato}, {"formant", blob.formant}, {"preserveFormants", blob.preserveFormants},
            {"curve", curve}, {"time", time}}));
    }
    return record({{"version", 1}, {"sampleRate", model.sampleRate}, {"duration", model.duration}, {"blobs", blobs},
        {"monophonic", model.monophonic}, {"harmonicFraction", model.harmonicFraction}, {"voicedFraction", model.voicedFraction}});
}

EditModel deserialize(const juce::var& value) {
    need((int)value["version"] == 1 && value["blobs"].isArray(), "Unsupported pitch state");
    EditModel model;
    model.sampleRate = value["sampleRate"];
    model.duration = value["duration"];
    model.monophonic = value["monophonic"];
    model.harmonicFraction = value["harmonicFraction"];
    model.voicedFraction = value["voicedFraction"];
    for (const auto& row : *value["blobs"].getArray()) {
        Blob blob;
        blob.id = row["id"].toString(); blob.first = row["first"]; blob.end = row["end"]; blob.centre = row["centre"];
        blob.transpose = row["transpose"]; blob.quantize = row["quantize"]; blob.quantizeShift = row["quantizeShift"];
        blob.drift = row["drift"]; blob.vibrato = row["vibrato"]; blob.formant = row["formant"]; blob.preserveFormants = row["preserveFormants"];
        need(row["curve"].isArray() && row["time"].isArray(), "Pitch curves and time map required");
        for (const auto& point : *row["curve"].getArray()) blob.curve.push_back({point["seconds"], point["nativeMidi"], point["baseMidi"], point["baseFormant"]});
        for (const auto& point : *row["time"].getArray()) blob.time.push_back({point["source"], point["target"]});
        model.blobs.push_back(std::move(blob));
    }
    validate(model);
    return model;
}

void validate(const EditModel& model) {
    need(std::isfinite(model.sampleRate) && model.sampleRate >= 8000 && model.sampleRate <= 192000
        && std::isfinite(model.duration) && model.duration > 0 && model.duration <= 600, "Invalid pitch audio range");
    std::vector<juce::String> ids;
    double previousEnd = 0;
    std::vector<std::pair<double, double>> targets;
    for (const auto& blob : model.blobs) {
        need(blob.id.isNotEmpty() && std::find(ids.begin(), ids.end(), blob.id) == ids.end(), "Pitch blob IDs must be unique");
        ids.push_back(blob.id);
        need(std::isfinite(blob.first) && std::isfinite(blob.end) && blob.first >= previousEnd - 1e-6 && blob.end > blob.first
            && blob.end <= model.duration + 1e-6, "Invalid or overlapping pitch source ranges");
        previousEnd = blob.end;
        need(std::isfinite(blob.centre) && std::isfinite(blob.transpose) && std::abs(blob.transpose) <= 24
            && std::isfinite(blob.quantize) && blob.quantize >= 0 && blob.quantize <= 1
            && std::isfinite(blob.quantizeShift) && std::abs(blob.quantizeShift) <= 12
            && std::isfinite(blob.drift) && blob.drift >= 0 && blob.drift <= 1
            && std::isfinite(blob.vibrato) && blob.vibrato >= 0 && blob.vibrato <= 2
            && std::isfinite(blob.formant) && std::abs(blob.formant) <= 24, "Invalid pitch edit parameter");
        double prior = -1;
        for (const auto& point : blob.curve) {
            need(std::isfinite(point.seconds) && point.seconds > prior && point.seconds >= blob.first - 1e-6 && point.seconds <= blob.end + 1e-6
                && std::isfinite(point.nativeMidi) && std::isfinite(point.baseMidi) && std::isfinite(point.baseFormant)
                && point.nativeMidi >= 0 && point.nativeMidi <= 127 && point.baseMidi >= 0 && point.baseMidi <= 127,
                "Invalid pitch curve");
            prior = point.seconds;
        }
        need(blob.time.size() >= 2 && std::abs(blob.time.front().source - blob.first) < 1e-6
            && std::abs(blob.time.back().source - blob.end) < 1e-6, "Pitch time map must cover the source range");
        for (size_t i = 0; i < blob.time.size(); ++i) {
            const auto& point = blob.time[i];
            need(std::isfinite(point.source) && std::isfinite(point.target) && point.target >= 0 && point.target <= model.duration + 1e-6,
                "Pitch time target is outside the audio source");
            if (i > 0) {
                const double sourceDelta = point.source - blob.time[i - 1].source;
                const double targetDelta = point.target - blob.time[i - 1].target;
                need(sourceDelta > 0 && targetDelta >= sourceDelta * .25 && targetDelta <= sourceDelta * 4, "Pitch time ratio must be .25..4");
            }
        }
        targets.emplace_back(blob.time.front().target, blob.time.back().target);
    }
    std::sort(targets.begin(), targets.end());
    for (size_t i = 1; i < targets.size(); ++i) need(targets[i].first >= targets[i - 1].second - 1e-6, "Pitch time targets overlap");
}

void split(EditModel& model, const juce::String& id, double seconds) {
    const auto found = std::find_if(model.blobs.begin(), model.blobs.end(), [&](const Blob& blob) { return blob.id == id; });
    need(found != model.blobs.end(), "Pitch blob not found");
    need(std::isfinite(seconds) && seconds >= found->first + .02 && seconds <= found->end - .02, "Split needs 20 ms on each side");
    const size_t index = (size_t)(found - model.blobs.begin());
    Blob left = *found;
    flatten(left);
    Blob right = left;
    right.id = juce::Uuid().toString(); left.end = seconds; right.first = seconds;
    left.time = sliceTime(*found, left.first, left.end); right.time = sliceTime(*found, right.first, right.end);
    std::erase_if(left.curve, [&](const CurvePoint& point) { return point.seconds > seconds; });
    std::erase_if(right.curve, [&](const CurvePoint& point) { return point.seconds < seconds; });
    left.centre = centre(left.curve); right.centre = centre(right.curve);
    model.blobs[index] = std::move(left);
    model.blobs.insert(model.blobs.begin() + index + 1, std::move(right));
    validate(model);
}

void merge(EditModel& model, const std::vector<juce::String>& ids) {
    need(ids.size() >= 2, "Select at least two pitch blobs");
    std::vector<size_t> indices;
    for (const auto& id : ids) {
        const auto found = std::find_if(model.blobs.begin(), model.blobs.end(), [&](const Blob& blob) { return blob.id == id; });
        need(found != model.blobs.end(), "Pitch blob not found");
        indices.push_back((size_t)(found - model.blobs.begin()));
    }
    std::sort(indices.begin(), indices.end());
    for (size_t i = 1; i < indices.size(); ++i) need(indices[i] == indices[i - 1] + 1, "Merge requires adjacent pitch blobs");
    Blob combined = model.blobs[indices.front()];
    flatten(combined);
    for (size_t i = 1; i < indices.size(); ++i) {
        Blob next = model.blobs[indices[i]];
        flatten(next);
        combined.end = next.end;
        if (combined.time.back().source == next.time.front().source) combined.time.pop_back();
        combined.time.insert(combined.time.end(), next.time.begin(), next.time.end());
        if (!combined.curve.empty() && !next.curve.empty() && combined.curve.back().seconds == next.curve.front().seconds)
            combined.curve.pop_back();
        combined.curve.insert(combined.curve.end(), next.curve.begin(), next.curve.end());
    }
    combined.centre = centre(combined.curve);
    model.blobs.erase(model.blobs.begin() + indices.front(), model.blobs.begin() + indices.back() + 1);
    model.blobs.insert(model.blobs.begin() + indices.front(), std::move(combined));
    validate(model);
}

RenderResult renderEdits(const juce::AudioBuffer<float>& input, const EditModel& model, const Progress& progress) {
    validate(model);
    need(std::abs(input.getNumSamples() / model.sampleRate - model.duration) < 1 / model.sampleRate, "Pitch source duration changed");
    RenderResult result;
    result.audio.makeCopyOf(input);
    juce::Array<juce::var> diagnostics;
    // Remove moved source material before placing any destinations. This permits
    // swaps without clearing an already rendered destination on the next pass.
    for (const auto& blob : model.blobs) {
        bool moved = false;
        for (const auto& point : blob.time) moved |= point.source != point.target;
        if (moved) {
            const int first = (int)std::llround(blob.first * model.sampleRate), end = (int)std::llround(blob.end * model.sampleRate);
            const int fade = (int)std::llround(model.sampleRate * .005);
            for (int at = std::max(0, first - fade); at < std::min(input.getNumSamples(), end + fade); ++at) {
                const double blend = std::clamp(std::min(at - first + fade, end + fade - 1 - at) / (double)fade, 0., 1.);
                for (int c = 0; c < input.getNumChannels(); ++c)
                    result.audio.setSample(c, at, (float)(result.audio.getSample(c, at) * (1 - blend)));
            }
        }
    }
    for (size_t b = 0; b < model.blobs.size(); ++b) {
        const auto& blob = model.blobs[b];
        if (!edited(blob)) continue;
        const auto targets = targetMidis(blob);
        for (size_t region = 1; region < blob.time.size(); ++region) {
            const auto& left = blob.time[region - 1]; const auto& right = blob.time[region];
            const int first = (int)std::llround(left.source * model.sampleRate), end = (int)std::llround(right.source * model.sampleRate);
            const int padding = (int)std::llround(model.sampleRate * .08);
            const int paddedFirst = std::max(0, first - padding), paddedEnd = std::min(input.getNumSamples(), end + padding);
            juce::AudioBuffer<float> segment(input.getNumChannels(), paddedEnd - paddedFirst);
            for (int c = 0; c < input.getNumChannels(); ++c) segment.copyFrom(c, 0, input, c, paddedFirst, segment.getNumSamples());
            RenderOptions options;
            options.timeRatio = (right.target - left.target) / (right.source - left.source);
            options.formantSemitones = blob.formant;
            options.preserveFormants = blob.preserveFormants;
            options.semitones = blob.curve.empty() ? blob.transpose + blob.quantizeShift * blob.quantize : 0;
            for (size_t i = 0; i < blob.curve.size(); ++i) {
                const auto& point = blob.curve[i];
                options.pitchCurve.push_back({point.seconds - paddedFirst / model.sampleRate, targets[i] - point.nativeMidi});
                options.formantCurve.push_back({point.seconds - paddedFirst / model.sampleRate, point.baseFormant});
            }
            const auto processed = render(segment, model.sampleRate, options, [&](double value) { if (progress) progress((b + value) / model.blobs.size()); });
            diagnostics.add(processed.diagnostics);
            const int targetFirst = (int)std::llround(left.target * model.sampleRate), targetEnd = (int)std::llround(right.target * model.sampleRate);
            const int readFirst = (int)std::llround((first - paddedFirst) * options.timeRatio);
            for (int at = targetFirst; at < targetEnd && at < result.audio.getNumSamples(); ++at) {
                const int from = readFirst + at - targetFirst;
                if (from >= processed.audio.getNumSamples()) break;
                const double blend = std::clamp(std::min(at - targetFirst, targetEnd - 1 - at) / (model.sampleRate * .005), 0., 1.);
                for (int c = 0; c < input.getNumChannels(); ++c) {
                    const double dry = result.audio.getSample(c, at);
                    result.audio.setSample(c, at, (float)(dry + blend * (processed.audio.getSample(c, from) - dry)));
                }
            }
            result.processingSeconds += processed.processingSeconds;
        }
    }
    result.version = "AFM cached PSOLA / Rubber Band R3";
    result.generatedFrames = result.audio.getNumSamples();
    result.diagnostics = record({{"regions", diagnostics}, {"extraLatencySamples", 0}});
    if (progress) progress(1);
    return result;
}
}
