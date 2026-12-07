#include "AudioClipEdits.h"
#include "ClipFades.h"
#include "Commands.h"
#include "MultiPattern.h"
#include "Warp.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace afm {
using namespace juce;

namespace {
using Audio = te::AudioClipBase;
using Duration = te::TimeDuration;

double optionalNumber(const var& p, const Identifier& key, double fallback, double low, double high) {
    return p.hasProperty(key) ? numberField(p, key, low, high) : fallback;
}

Audio& audioClip(Session& session, const var& p) {
    auto* audio = dynamic_cast<Audio*>(session.clip(stringField(p, "clipId")));
    require(audio != nullptr, "Audio clip required");
    if (auto* owner = dynamic_cast<te::AudioTrack*>(audio->getTrack())) requireEditableClips(*owner);
    require(!audio->state.hasProperty(patternProperty) && !audio->state.hasProperty(patternInstanceProperty), "Detach the pattern instance first");
    return *audio;
}

double sourceSeconds(const Audio& audio) {
    return te::AudioFile(audio.edit.engine, audio.getOriginalFile()).getLength();
}

// ---------------- slip ----------------
var slip(Session& session, const var& p) {
    auto& audio = audioClip(session, p);
    require(!warpState(audio).isValid(), "Slip is not available on a warped clip: move its warp markers instead");
    require(!audio.isLooping(), "Slip is not available on a looping clip");
    const auto delta = numberField(p, "deltaBeats", -100000, 100000);
    const auto position = audio.getPosition();
    const auto beatsPerSecond = audio.edit.tempoSequence.getBeatsPerSecondAt(position.getStart());
    const auto window = position.getLength().inSeconds();
    const auto available = sourceSeconds(audio) / std::max(1e-9, audio.getSpeedRatio());
    const auto wanted = position.offset.inSeconds() - delta / beatsPerSecond;   // content right = an earlier part of the source
    const auto offset = std::clamp(wanted, 0.0, std::max(0.0, available - window));
    const auto shift = offset - position.offset.inSeconds();
    if (std::abs(shift) < 1e-9) return object({{"offsetSeconds", offset}, {"clamped", std::abs(wanted - offset) > 1e-9}});
    const auto fadeIn = sourceClipFade(audio, true), fadeOut = sourceClipFade(audio, false);
    audio.setPosition({position.time, Duration::fromSeconds(offset)});
    setClipFadeSpans(audio, fadeIn, fadeOut, shift);   // the fades stay at the clip's edges
    return object({{"offsetSeconds", offset}, {"clamped", std::abs(wanted - offset) > 1e-9}});
}

// ---------------- stretch ----------------
var stretch(Session& session, const var& p) {
    auto& audio = audioClip(session, p);
    require(!warpState(audio).isValid(), "Stretch a warped clip with its warp markers");
    require(!audio.getAutoTempo(), "This clip follows the project tempo: turn tempo following off to stretch it by hand");
    require(!audio.isLooping(), "Time stretch is not available on a looping clip");
    auto& edit = audio.edit;
    const auto position = audio.getPosition();
    const auto oldBeats = clipLength(audio);
    const auto newStart = numberField(p, "startBeat", 0, 1000000);
    const auto newBeats = numberField(p, "lengthBeats", 0.001, 1000000);
    const te::TimeRange range{beatTime(edit, newStart), beatTime(edit, newStart + newBeats)};
    require(range.getEnd() <= te::Edit::getMaximumEditEnd() && range.getLength() >= te::Clip::minimumLength, "The stretched clip does not fit the project");
    const auto ratio = range.getLength().inSeconds() / position.getLength().inSeconds();
    require(ratio >= .25 - 1e-9 && ratio <= 4 + 1e-9, "Stretch between 25% and 400% of the clip's length");
    const auto speed = audio.getSpeedRatio() / ratio;
    require(speed >= te::ClipConstants::speedRatioMin && speed <= te::ClipConstants::speedRatioMax, "That stretch is beyond the clip's speed range");
    auto fadeIn = sourceClipFade(audio, true), fadeOut = sourceClipFade(audio, false);
    for (auto* fade : {&fadeIn, &fadeOut}) { fade->start *= ratio; fade->end *= ratio; }
    auto envelope = readClipGain(audio);
    for (auto& point : envelope) point.beat *= newBeats / std::max(1e-9, oldBeats);
    if (audio.getTimeStretchMode() == te::TimeStretcher::disabled) audio.setTimeStretchMode(te::TimeStretcher::defaultMode);
    audio.setAutoPitch(false);
    audio.setSpeedRatio(speed);
    audio.setPosition({range, position.offset * ratio});   // the same source sample stays at the clip's start
    setClipFadeSpans(audio, fadeIn, fadeOut, 0.0);
    if (!envelope.empty()) replaceClipGain(audio, envelope);
    return object({{"speedRatio", audio.getSpeedRatio()}, {"percent", ratio * 100}});
}

// ---------------- repeat ----------------
var repeat(Session& session, const var& p) {
    const auto count = integerField(p, "count", 1, 64);
    auto current = stringField(p, "clipId");
    session.clip(current);
    Array<var> ids;
    for (int i = 0; i < count; ++i) {
        const auto copy = session.execute("clip.duplicate", object({{"clipId", current}}));
        current = copy["clipId"].toString();
        ids.add(current);
    }
    return object({{"clipIds", ids}});
}

// ---------------- silence ----------------
struct SilenceSettings {
    double thresholdDb, minSilence, pre, post, minRegion;
};
SilenceSettings silenceSettings(const var& p) {
    return {optionalNumber(p, "thresholdDb", -40, -96, 0), optionalNumber(p, "minSilenceMs", 100, 1, 10000) * .001,
            optionalNumber(p, "preMs", 10, 0, 2000) * .001, optionalNumber(p, "postMs", 60, 0, 5000) * .001,
            optionalNumber(p, "minRegionMs", 30, 0, 10000) * .001};
}
struct Detection {
    std::vector<std::pair<double, double>> regions;   // timeline beats
    Array<var> levels;                                // clip-time level overview, dBFS
};

/** The sounding regions of the clip: the source under the clip's window, read in blocks, with the gaps shorter than
 *  minSilence closed, pre / post time added and regions shorter than minRegion dropped (Logic's Strip Silence). */
Detection detect(Audio& audio, const SilenceSettings& settings) {
    require(!warpState(audio).isValid(), "Strip silence is not available on a warped clip");
    AudioFormatManager formats; formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(audio.getOriginalFile()));
    require(reader != nullptr, "Cannot read audio source");
    const auto position = audio.getPosition();
    const auto speed = audio.getSpeedRatio();
    const auto duration = reader->lengthInSamples / reader->sampleRate;
    auto first = position.offset.inSeconds() * speed, last = first + position.getLength().inSeconds() * speed;
    const bool reversed = audio.getIsReversed();
    if (reversed) { const auto saved = first; first = duration - last; last = duration - saved; }
    first = std::clamp(first, 0.0, duration); last = std::clamp(last, first, duration);
    const auto hop = std::max<int64>(16, (int64)std::llround(.005 * reader->sampleRate));   // 5 ms blocks
    const auto start = (int64)std::llround(first * reader->sampleRate), end = (int64)std::llround(last * reader->sampleRate);
    std::vector<float> peaks;
    AudioBuffer<float> buffer((int)std::max(1u, reader->numChannels), (int)hop);
    for (int64 frame = start; frame < end; frame += hop) {
        const auto n = (int)std::min(hop, end - frame);
        require(reader->read(&buffer, 0, n, frame, true, true), "Cannot read audio source");
        float peak = 0;
        for (int c = 0; c < buffer.getNumChannels(); ++c) peak = std::max(peak, buffer.getMagnitude(c, 0, n));
        peaks.push_back(std::isfinite(peak) ? peak : 0.0f);
    }
    if (reversed) std::reverse(peaks.begin(), peaks.end());   // now in clip (timeline) order
    const auto blockSeconds = hop / reader->sampleRate / speed;   // a block's length on the timeline
    const auto threshold = (float)Decibels::decibelsToGain(settings.thresholdDb);
    std::vector<std::pair<double, double>> runs;   // clip seconds
    for (size_t i = 0; i < peaks.size();) {
        if (peaks[i] < threshold) { ++i; continue; }
        auto j = i;
        while (j < peaks.size() && peaks[j] >= threshold) ++j;
        runs.push_back({i * blockSeconds, j * blockSeconds});
        i = j;
    }
    std::vector<std::pair<double, double>> merged;
    for (const auto& run : runs) {
        if (!merged.empty() && run.first - merged.back().second < settings.minSilence) merged.back().second = run.second;
        else merged.push_back(run);
    }
    const auto window = position.getLength().inSeconds();
    Detection result;
    for (auto [a, b] : merged) {
        if (b - a < settings.minRegion) continue;
        a = std::max(0.0, a - settings.pre); b = std::min(window, b + settings.post);
        if (!result.regions.empty()) {
            auto& previous = result.regions.back();
            if (a <= previous.second) { previous.second = b; continue; }
        }
        result.regions.push_back({a, b});
    }
    for (auto& [a, b] : result.regions) {
        a = timeBeat(audio.edit, position.getStart() + Duration::fromSeconds(a));
        b = timeBeat(audio.edit, position.getStart() + Duration::fromSeconds(b));
    }
    // A level overview for the dialog's picture: at most 400 columns of the blocks' peak level.
    const auto columns = std::min<size_t>(400, peaks.size());
    for (size_t c = 0; c < columns; ++c) {
        float peak = 0;
        for (auto i = c * peaks.size() / columns; i < (c + 1) * peaks.size() / columns; ++i) peak = std::max(peak, peaks[i]);
        result.levels.add(std::round(std::max(-96.0f, Decibels::gainToDecibels(peak, -96.0f)) * 10.0f) / 10.0f);
    }
    return result;
}

var describe(Audio& audio, const Detection& detection) {
    Array<var> regions;
    double sounding = 0;
    for (const auto& [a, b] : detection.regions) { regions.add(Array<var>{a, b}); sounding += b - a; }
    const auto startBeat = timeBeat(audio.edit, audio.getPosition().getStart());
    const auto length = clipLength(audio);
    return object({{"clipId", audio.itemID.toString()}, {"startBeat", startBeat}, {"lengthBeats", length},
        {"regions", regions}, {"silentFraction", length > 0 ? std::clamp(1.0 - sounding / length, 0.0, 1.0) : 0.0},
        {"levels", detection.levels}});
}

var stripSilence(Session& session, const var& p) {
    auto& audio = audioClip(session, p);
    const auto detection = detect(audio, silenceSettings(p));
    require(!detection.regions.empty(), "The whole clip is below the threshold: lower the threshold");
    const auto fadeMs = optionalNumber(p, "fadeMs", 5, 0, 500);
    const auto clipStart = timeBeat(audio.edit, audio.getPosition().getStart());
    const auto clipEnd = timeBeat(audio.edit, audio.getPosition().getEnd());
    constexpr double edgeTolerance = 1e-6;
    std::vector<double> cuts;
    for (const auto& [a, b] : detection.regions)
        for (const auto beat : {a, b})
            if (beat > clipStart + edgeTolerance && beat < clipEnd - edgeTolerance) cuts.push_back(beat);
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double x, double y) { return std::abs(x - y) < edgeTolerance; }), cuts.end());
    // Split left to right; each piece remembers its span on the timeline.
    struct Piece { String id; double start, end; };
    std::vector<Piece> pieces;
    auto current = audio.itemID.toString();
    auto from = clipStart;
    for (const auto cut : cuts) {
        const auto split = session.execute("clip.split", object({{"clipId", current}, {"beat", cut}}));
        const auto& ids = *split["clipIds"].getArray();
        pieces.push_back({ids[0].toString(), from, cut});
        current = ids[1].toString();
        from = cut;
    }
    pieces.push_back({current, from, clipEnd});
    const auto sounding = [&](const Piece& piece) {
        const auto middle = (piece.start + piece.end) / 2;
        return std::any_of(detection.regions.begin(), detection.regions.end(), [&](const auto& r) { return middle > r.first && middle < r.second; });
    };
    Array<var> removed, kept;
    for (const auto& piece : pieces) (sounding(piece) ? kept : removed).add(piece.id);
    if (!removed.isEmpty()) session.execute("clip.delete", object({{"clipIds", removed}}));
    // Short fades on the new cut edges (the clip's own outer fades stay as they were).
    if (fadeMs > 0)
        for (const auto& piece : pieces) {
            if (!sounding(piece)) continue;
            auto* clip = dynamic_cast<Audio*>(session.clip(piece.id));
            if (clip == nullptr) continue;
            const auto half = clip->getPosition().getLength().inSeconds() * 1000 / 2;
            const auto length = std::min(fadeMs, half);
            DynamicObject::Ptr fades = new DynamicObject();
            fades->setProperty("clipId", piece.id);
            if (piece.start > clipStart + edgeTolerance && clip->getFadeIn().inSeconds() * 1000 < length) fades->setProperty("fadeInMs", length);
            if (piece.end < clipEnd - edgeTolerance && clip->getFadeOut().inSeconds() * 1000 < length) fades->setProperty("fadeOutMs", length);
            if (fades->getProperties().size() > 1) session.execute("clip.audio_set", var(fades.get()));
        }
    return object({{"clipIds", kept}, {"removed", removed.size()}});
}
}

bool handlesAudioClipEdit(const String& method) {
    return method == "clip.slip" || method == "clip.stretch" || method == "clip.repeat" || method == "clip.strip_silence"
        || method == "audio.silence_detect";
}

var executeAudioClipEdit(Session& session, const String& method, const var& p) {
    if (method == "clip.slip") return slip(session, p);
    if (method == "clip.stretch") return stretch(session, p);
    if (method == "clip.repeat") return repeat(session, p);
    if (method == "clip.strip_silence") return stripSilence(session, p);
    if (method == "audio.silence_detect") {
        auto& audio = audioClip(session, p);
        return describe(audio, detect(audio, silenceSettings(p)));
    }
    throw std::runtime_error("Unknown audio clip edit");
}
}
