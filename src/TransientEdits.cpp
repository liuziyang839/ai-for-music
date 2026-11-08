#include "AudioTransients.h"
#include "Commands.h"
#include "DrumRack.h"
#include "Groove.h"
#include "SlicePads.h"
#include "TransientEdits.h"

namespace afm {
using namespace juce;
namespace {
constexpr auto sliceMargin = te::TimeDuration::fromSeconds(.001001);
constexpr auto detectedEdgeMargin = te::TimeDuration::fromSeconds(.008);
constexpr double timeEpsilon = 1e-7;

te::WaveAudioClip& eligibleSource(te::Clip& clip) {
    const auto reason = warpEligibility(clip);
    require(reason.isEmpty(), reason);
    return static_cast<te::WaveAudioClip&>(clip);
}
}

TransientSource::TransientSource(te::Clip& input)
    : clip(eligibleSource(input)), startBeat(timeBeat(clip.edit, position.getStart())),
      endBeat(timeBeat(clip.edit, position.getEnd())), duration(info.getLengthInSeconds()),
      offsetBeats(map.empty() ? 0.0 : clip.getOffsetInBeats().inBeats()) {
    require(file.existsAsFile() && duration > 0 && info.sampleRate >= 1000 && info.sampleRate <= 384000,
        "Audio source is unavailable");
    require(map.empty() || map.size() >= 2, "Warp map is unavailable");
    require(std::clamp(last(), 0.0, duration) > std::clamp(first(), 0.0, duration), "Audio clip has no visible source audio");
}

double TransientSource::first() const {
    return map.empty() ? position.offset.inSeconds() : warpSourceAtBeat(map, offsetBeats);
}
double TransientSource::last() const {
    return map.empty() ? (position.offset + position.getLength()).inSeconds() : warpSourceAtBeat(map, offsetBeats + endBeat - startBeat);
}
double TransientSource::toBeat(double source) const {
    return map.empty() ? timeBeat(clip.edit, position.getStartOfSource() + te::TimeDuration::fromSeconds(source))
                       : startBeat - offsetBeats + warpBeatAtSource(map, source);
}
String transientSourceVersion(const File& file) {
    return String::toHexString(file.getFullPathName().hashCode64()) + ":" + String(file.getSize())
        + ":" + String(file.getLastModificationTime().toMilliseconds());
}
String TransientSource::version() const { return transientSourceVersion(file); }

namespace {
std::vector<double> readOnsets(const TransientSource& source, const var& p) {
    auto* items = p["sourceSeconds"].getArray();
    require(items && !items->isEmpty() && items->size() <= maxWarpAnchors,
        "Choose 1 to 256 transient markers");
    const auto start = std::max(0.0, source.first()), end = std::min(source.duration, source.last());
    std::vector<double> points;
    for (const auto& item : *items) {
        const auto seconds = numberField(object({{"point", item}}), "point", start, end);
        require(seconds > start + timeEpsilon && seconds < end - timeEpsilon, "Choose transients inside the visible clip");
        points.push_back(seconds);
    }
    std::sort(points.begin(), points.end());
    require(std::adjacent_find(points.begin(), points.end(), [&](double a, double b) { return (b - a) * source.info.sampleRate < 0.5; })
        == points.end(), "Use each transient once");
    return points;
}

bool putAnchor(WarpMap& map, WarpAnchor point, double rate) {
    auto it = std::lower_bound(map.begin(), map.end(), point.sourceSeconds,
        [](const WarpAnchor& a, double seconds) { return a.sourceSeconds < seconds; });
    if (it == map.begin() || it == map.end() || !warpSegmentFits(*std::prev(it), point, rate) || !warpSegmentFits(point, *it, rate))
        return false;
    require(map.size() < maxWarpAnchors, "Choose fewer transients to stay within 256 Warp anchors");
    map.insert(it, point);
    return true;
}

double gridBeat(const te::Edit& edit, double beat, double grid) {
    const auto bar = meterBarAt(edit.tempoSequence, beat);
    const auto at = std::min(bar.end, bar.start + std::round((beat - bar.start) / grid) * grid);
    return bar.end - beat < std::abs(beat - at) ? bar.end : at;
}

struct Correction {
    double sourceSeconds, anchorSeconds, before, desired;
    String status;
};

var planAlignment(const TransientSource& source, const std::vector<double>& points, const String& mode,
                  const std::function<std::optional<double>(double)>& desiredBeat) {
    const bool groove = mode == "groove";
    require(source.first() >= -timeEpsilon && source.last() <= source.duration + timeEpsilon,
        "Trim the clip to its source before quantizing transients");
    const auto span = source.last() - source.first();
    require(span > 0, "Audio clip is empty");
    const double beatsPerSecond = (source.endBeat - source.startBeat) / span;
    auto anchors = source.map.empty() ? WarpMap{{0, 0}, {source.duration, source.duration * beatsPerSecond}} : source.map;
    const auto origin = source.startBeat - (source.map.empty() ? source.first() * beatsPerSecond : source.offsetBeats);
    const auto pin = [&](double seconds, double beat) {
        if (std::any_of(anchors.begin(), anchors.end(), [&](const auto& a) { return std::abs(seconds - a.sourceSeconds) <= timeEpsilon; })) return;
        require(putAnchor(anchors, {seconds, beat - origin}, source.info.sampleRate),
            "The clip edge is too close to another Warp anchor");
    };
    pin(source.first(), source.startBeat);
    pin(source.last(), source.endBeat);
    const auto rate = source.info.sampleRate;
    std::vector<Correction> corrections;
    int added = 0, moved = 0, conflicts = 0;
    for (const auto seconds : points) {
        const auto before = source.toBeat(seconds);
        const auto target = desiredBeat(before);
        auto anchorSeconds = seconds;
        String state = "near_anchor";
        const auto existing = std::find_if(anchors.begin(), anchors.end(), [&](const auto& a) { return std::abs(seconds - a.sourceSeconds) * rate < 0.5; });
        if (existing != anchors.end()) {
            anchorSeconds = existing->sourceSeconds;
            const bool interior = anchorSeconds > source.first() + timeEpsilon && anchorSeconds < source.last() - timeEpsilon;
            state = groove && interior && target ? "pinned" : "existing_anchor";
        } else if (putAnchor(anchors, {seconds, before - origin}, rate)) {
            ++added;
            state = target ? "pinned" : "skipped";
        }
        corrections.push_back({seconds, anchorSeconds, before, target.value_or(before), state});
    }
    // Prefer the transient closest to its grid line when two hits compete for
    // the same position. Keep an unsafe move pinned at its original beat.
    std::vector<Correction*> candidates;
    for (auto& c : corrections) if (c.status == "pinned") candidates.push_back(&c);
    std::stable_sort(candidates.begin(), candidates.end(), [](const Correction* a, const Correction* b) {
        return std::abs(a->desired - a->before) < std::abs(b->desired - b->before);
    });
    for (auto* c : candidates) {
        if (std::abs(c->desired - c->before) < timeEpsilon) continue;
        auto it = std::find_if(anchors.begin(), anchors.end(), [&](const auto& a) { return a.sourceSeconds == c->anchorSeconds; });
        const WarpAnchor target{c->anchorSeconds, c->desired - origin};
        if (warpSegmentFits(*std::prev(it), target, rate) && warpSegmentFits(target, *std::next(it), rate)) {
            *it = target;
            c->status = "aligned";
            ++moved;
        } else { c->status = "conflict"; ++conflicts; }
    }
    Array<var> result, serialized;
    for (const auto& c : corrections)
        result.add(object({{"sourceSeconds", c.sourceSeconds}, {"beforeBeat", c.before},
            {"targetBeat", origin + warpBeatAtSource(anchors, c.sourceSeconds)}, {"status", c.status}}));
    for (const auto& a : anchors) serialized.add(object({{"sourceSeconds", a.sourceSeconds}, {"targetBeat", a.targetBeat}}));
    return object({{"mode", mode}, {"sourceVersion", source.version()}, {"positions", result}, {"anchors", serialized},
        {"canApply", groove ? moved > 0 : added > 0}, {"added", added}, {"moved", moved}, {"conflicts", conflicts}, {"sourceBpm", beatsPerSecond * 60}});
}

var planSlices(const TransientSource& source, const std::vector<double>& points) {
    require(!source.clip.isGrouped(), "Ungroup the clip before slicing at transients");
    auto previous = source.position.getStart();
    Array<var> cuts;
    for (const auto seconds : points) {
        const auto beat = source.toBeat(seconds);
        const auto at = beatTime(source.clip.edit, beat);
        require(at - previous >= sliceMargin && source.position.getEnd() - at >= sliceMargin,
            "Leave at least 1 ms between slices and the clip edges");
        cuts.add(object({{"sourceSeconds", seconds}, {"beforeBeat", beat}, {"targetBeat", beat}, {"status", "slice"}}));
        previous = at;
    }
    return object({{"mode", "slice"}, {"sourceVersion", source.version()}, {"positions", cuts},
        {"canApply", true}, {"sliceCount", cuts.size() + 1}});
}

var planPads(const TransientSource& source, const std::vector<double>& points, const var& p) {
    const auto count = (int)points.size() + 1;
    require(source.info.numChannels == 1 || source.info.numChannels == 2, "Choose a mono or stereo clip for drum slices");
    require(count <= drumPadLimit, "Use up to 32 pads; choose at most 31 cut points");
    const int firstNote = p.hasProperty("firstNote") ? integerField(p, "firstNote", 0, 127) : 36;
    require(firstNote + count <= 128, "The pad range must end at MIDI note 127 or lower");
    const auto length = source.endBeat - source.startBeat;
    require(source.startBeat >= 0 && source.startBeat <= 1000000 && length >= .0625 && length <= 4096,
        "Choose a clip between 1/16 and 4096 beats for slice MIDI");
    auto result = planSlices(source, points);
    const auto& cuts = *result["positions"].getArray();
    const auto frameAt = [&](double beat) { return std::llround(beatTime(source.clip.edit, beat).inSeconds() * slicePadSampleRate); };
    auto previousBeat = source.startBeat;
    auto previousFrame = frameAt(previousBeat);
    require(frameAt(source.endBeat) - previousFrame <= drumRackMaxFrames, "Drum rack sample memory limit reached");
    Array<var> pads;
    for (int i = 0; i < count; ++i) {
        const auto beat = i < cuts.size() ? (double)cuts[i]["targetBeat"] : source.endBeat;
        const auto frame = frameAt(beat);
        const auto frames = frame - previousFrame;
        require(frames >= drumPadMinFrames && beat - previousBeat >= .001, "Leave more space between slice MIDI notes");
        require(frames <= drumPadMaxSeconds * slicePadSampleRate, "Each drum pad can hold up to 30 seconds; add more cut points");
        pads.add(object({{"note", firstNote + i}, {"startBeat", previousBeat}, {"endBeat", beat}, {"frames", (int)frames}}));
        previousBeat = beat;
        previousFrame = frame;
    }
    auto* data = result.getDynamicObject();
    data->setProperty("mode", "pads");
    data->setProperty("pads", pads);
    data->setProperty("sampleRate", slicePadSampleRate);
    data->setProperty("muteSource", !p.hasProperty("muteSource") || boolField(p, "muteSource"));
    return result;
}
}

var Session::executeTransients(const String& method, const var& p) {
    const auto id = stringField(p, "clipId");
    TransientSource source(*clip(id));
    const auto first = std::clamp(source.first(), 0.0, source.duration), last = std::clamp(source.last(), first, source.duration);
    if (method == "audio.transients") {
        const auto from = p.hasProperty("startSeconds") ? numberField(p, "startSeconds", first, last) : first;
        const auto to = p.hasProperty("endSeconds") ? numberField(p, "endSeconds", from, last) : last;
        require(to > from && to - from <= 600, "Choose a source range of up to 600 seconds");
        const auto sensitivity = p.hasProperty("sensitivity") ? numberField(p, "sensitivity", 0, 1) : .6;
        const auto gap = p.hasProperty("minimumGapMs") ? numberField(p, "minimumGapMs", 12, 500) : 50;
        const auto rate = source.info.sampleRate;
        const auto begin = (int64)std::ceil(from * rate - 1e-6), end = (int64)std::ceil(to * rate - 1e-6);
        require(end > begin && end <= source.info.lengthInSamples, "The transient range has no audio samples");
        if (!transientAnalysis) transientAnalysis = std::make_unique<TransientAnalysis>();
        auto result = transientAnalysis->inspect(source.file, rate, begin, end, sensitivity, gap);
        auto* data = result.getDynamicObject();
        data->setProperty("sourceVersion", source.version());
        data->setProperty("startSeconds", from);
        data->setProperty("endSeconds", to);
        if (auto* markers = data->getProperty("markers").getArray()) for (const auto& hit : *markers) {
            const auto beat = source.toBeat(hit["sourceSeconds"]);
            const auto time = beatTime(*edit, beat);
            auto* marker = hit.getDynamicObject();
            marker->setProperty("beat", beat);
            marker->setProperty("editable", time - source.position.getStart() >= detectedEdgeMargin
                && source.position.getEnd() - time >= detectedEdgeMargin);
        }
        return result;
    }

    const bool apply = method == "audio.transient_apply";
    if (apply || p.hasProperty("sourceVersion"))
        require(stringField(p, "sourceVersion") == source.version(), "Audio source changed; detect transients again");
    if (apply) require(!edit->getTransport().isRecording(), "Stop recording before editing transients");
    const auto mode = stringField(p, "mode");
    require(mode == "slice" || mode == "quantize" || mode == "pads" || mode == "groove", "Choose slice, quantize, pads or groove");
    const auto points = readOnsets(source, p);
    if (mode == "pads") {
        auto plan = planPads(source, points, p);
        if (apply) plan.getDynamicObject()->setProperty("jobId", startSlicePads(source.clip, plan));
        return plan;
    }
    var result;
    if (mode == "slice") result = planSlices(source, points);
    else if (mode == "groove") {
        const auto grooveId = stringField(p, "grooveId");
        const auto groove = readGroove(*edit, grooveId);
        const auto settings = grooveSettings(p);
        const auto origin = settings.origin(*edit, source.startBeat);
        result = planAlignment(source, points, mode, [&](double beat) -> std::optional<double> {
            if (auto target = groove.match(beat, origin, settings.capture))
                return beat + (target->beat - beat) * settings.timing;
            return std::nullopt;
        });
        result.getDynamicObject()->setProperty("grooveId", grooveId);
    } else {
        const auto grid = numberField(p, "grid", .03125, 4);
        const auto strength = p.hasProperty("strength") ? numberField(p, "strength", 0, 1) : 1.0;
        result = planAlignment(source, points, mode, [&](double beat) {
            return beat + (gridBeat(*edit, beat, grid) - beat) * strength;
        });
    }
    if (!apply) return result;
    require((bool)result["canApply"], mode == "groove" ? "No audio onsets would change with this groove"
        : "The selected transients already have Warp anchors");
    if (mode == "slice") {
        Array<var> ids;
        ids.add(id);
        const auto& cuts = *result["positions"].getArray();
        for (int i = cuts.size(); --i >= 0;) {
            const auto split = executeClips("clip.split", object({{"clipId", id}, {"beat", cuts[i]["targetBeat"]}}));
            ids.insert(1, (*split["clipIds"].getArray())[1]);
        }
        result.getDynamicObject()->setProperty("clipIds", ids);
    } else {
        if (source.map.empty()) executeWarp("warp.enable", object({{"clipId", id}, {"sourceBpm", result["sourceBpm"]}}));
        executeWarp("warp.set", object({{"clipId", id}, {"anchors", result["anchors"]}}));
    }
    return result;
}
}
