#include "SampleEditorTimeline.h"

namespace afm::sampleEditor {
using namespace juce;
namespace {
constexpr double epsilon = 1e-6;
bool near(double a, double b) { return std::abs(a - b) < epsilon; }
bool same(SourceFade a, SourceFade b) { return near(a.start, b.start) && near(a.end, b.end); }
bool same(Point a, Point b) { return near(a.frame, b.frame) && near(a.db, b.db); }
bool same(WarpAnchor a, WarpAnchor b) { return near(a.sourceSeconds, b.sourceSeconds) && near(a.targetBeat, b.targetBeat); }

void transformWarp(WarpMap& anchors, const Splice& splice, double rate) {
    if (splice.removed == splice.inserted || anchors.size() < 2) return;
    const double first = splice.start / rate, past = (splice.start + splice.removed) / rate;
    const double firstBeat = warpBeatAtSource(anchors, first);
    const double pastBeat = warpBeatAtSource(anchors, past);
    const double removedBeats = pastBeat - firstBeat;
    const double insertedBeats = splice.removed > 0 ? removedBeats * splice.inserted / splice.removed
        : (warpBeatAtSource(anchors, first + 1 / rate) - firstBeat) * splice.inserted;
    const auto beatDelta = insertedBeats - removedBeats;
    const auto nextPast = (splice.start + splice.inserted) / rate;
    WarpMap mapped;
    const auto add = [&](double seconds, double beat) {
        if (mapped.empty() || seconds - mapped.back().sourceSeconds > 1e-10)
            mapped.push_back({seconds, beat});
    };
    for (const auto& anchor : anchors) {
        if (anchor.sourceSeconds >= first - 1e-10) break;
        add(anchor.sourceSeconds, anchor.targetBeat);
    }
    add(first, firstBeat);
    if (splice.removed > 0 && splice.inserted > 0) {
        const auto scale = (double)splice.inserted / splice.removed;
        for (const auto& anchor : anchors)
            if (anchor.sourceSeconds > first && anchor.sourceSeconds < past)
                add(first + (anchor.sourceSeconds - first) * scale, firstBeat + (anchor.targetBeat - firstBeat) * scale);
    }
    add(nextPast, firstBeat + insertedBeats);
    for (const auto& anchor : anchors)
        if (anchor.sourceSeconds > past)
            add(anchor.sourceSeconds + (splice.inserted - splice.removed) / rate, anchor.targetBeat + beatDelta);
    require(mapped.size() >= 2 && mapped.size() <= maxWarpAnchors, "Sample edit would leave an invalid number of Warp anchors");
    anchors = std::move(mapped);
}
}

Timeline Timeline::capture(const te::WaveAudioClip& clip, double rate) {
    Timeline snapshot;
    snapshot.anchors = readWarp(warpState(clip));
    const auto pos = clip.getPosition();
    snapshot.first = snapshot.sourceFrameAt(clip, pos.getStart(), rate);
    snapshot.last = snapshot.sourceFrameAt(clip, pos.getEnd(), rate);
    const auto fade = [&](bool incoming) {
        const auto span = sourceClipFade(clip, incoming);
        const auto origin = pos.getStartOfSource();
        return SourceFade{snapshot.sourceFrameAt(clip, origin + te::TimeDuration::fromSeconds(span.start), rate),
            snapshot.sourceFrameAt(clip, origin + te::TimeDuration::fromSeconds(span.end), rate)};
    };
    snapshot.in = fade(true);
    snapshot.out = fade(false);
    const auto beat = clip.getStartBeat().inBeats();
    for (const auto& point : readClipGain(clip))
        snapshot.gain.push_back({snapshot.sourceFrameAt(clip, beatTime(clip.edit, beat + point.beat), rate), point.db});
    return snapshot;
}

Timeline Timeline::decode(const var& data) {
    Timeline result;
    result.first = data["first"];
    result.last = data["last"];
    result.in = {(double)data["inStart"], (double)data["inEnd"]};
    result.out = {(double)data["outStart"], (double)data["outEnd"]};
    if (const auto* points = data["gain"].getArray())
        for (const auto& point : *points) result.gain.push_back({(double)point["frame"], (double)point["db"]});
    if (const auto* anchors = data["warp"].getArray())
        for (const auto& anchor : *anchors) result.anchors.push_back({(double)anchor["seconds"], (double)anchor["beat"]});
    return result;
}

var Timeline::encode() const {
    Array<var> points, warp;
    for (const auto& point : gain) points.add(object({{"frame", point.frame}, {"db", point.db}}));
    for (const auto& anchor : anchors) warp.add(object({{"seconds", anchor.sourceSeconds}, {"beat", anchor.targetBeat}}));
    return object({{"first", first}, {"last", last}, {"inStart", in.start}, {"inEnd", in.end},
        {"outStart", out.start}, {"outEnd", out.end}, {"gain", points}, {"warp", warp}});
}

void Timeline::transform(const Splices& splices, double rate) {
    for (const auto& splice : splices) {
        if (splice.removed == splice.inserted) continue;
        first = splice.map(first);
        last = splice.map(last, true);
        const auto mapFade = [&](SourceFade& fade) {
            if (near(fade.start, fade.end)) {
                fade.start = fade.end = splice.map(fade.start);
                return;
            }
            fade.start = splice.map(fade.start);
            fade.end = splice.map(fade.end, true);
        };
        mapFade(in);
        mapFade(out);
        auto next = std::vector<Point>();
        next.reserve(gain.size());
        for (const auto& point : gain) {
            if (splice.inserted == 0 && point.frame > splice.start && point.frame < splice.start + splice.removed) continue;
            const Point mapped{splice.map(point.frame, true), point.db};
            if (!next.empty() && near(next.back().frame, mapped.frame)) next.back() = mapped;
            else next.push_back(mapped);
        }
        gain = std::move(next);
        transformWarp(anchors, splice, rate);
    }
}

double Timeline::sourceFrameAt(const te::WaveAudioClip& clip, te::TimePosition time, double rate) const {
    const auto pos = clip.getPosition();
    if (anchors.size() < 2) return (pos.offset + (time - pos.getStart())).inSeconds() * rate * clip.getSpeedRatio();
    const auto relativeBeat = timeBeat(clip.edit, time) - clip.getStartBeat().inBeats();
    return warpSourceAtBeat(anchors, clip.getOffsetInBeats().inBeats() + relativeBeat) * rate;
}

te::TimePosition Timeline::timeAt(const te::WaveAudioClip& clip, double frame, double rate) const {
    const auto start = clip.getPosition().getStart();
    if (anchors.size() < 2) return start + te::TimeDuration::fromSeconds((frame - first) / (rate * clip.getSpeedRatio()));
    const auto beat = clip.getStartBeat().inBeats() + warpBeatAtSource(anchors, frame / rate)
        - warpBeatAtSource(anchors, first / rate);
    return beatTime(clip.edit, beat);
}

te::ClipPosition Timeline::position(const te::WaveAudioClip& clip, double rate) const {
    const auto start = clip.getPosition().getStart();
    const auto offset = anchors.size() < 2 ? te::TimeDuration::fromSeconds(first / (rate * clip.getSpeedRatio()))
        : warpOffsetAt(clip.edit, start, warpBeatAtSource(anchors, first / rate));
    const auto end = timeAt(clip, last, rate);
    require(end <= te::Edit::getMaximumEditEnd() && end - start >= te::Clip::minimumLength,
        "Sample edit would leave a clip outside the supported timeline length");
    return {{start, end}, offset};
}

void Timeline::apply(te::WaveAudioClip& clip, double rate) const {
    auto* undo = clip.getUndoManager();
    const auto oldWarp = warpState(clip);
    if (anchors != readWarp(oldWarp)) {
        if (oldWarp.isValid()) clip.state.removeChild(oldWarp, undo);
        if (!anchors.empty()) {
            auto next = te::createValueTree(te::IDs::AFM_WARP, "version", Uuid().toString(), "previousSync", oldWarp["previousSync"]);
            for (const auto& anchor : anchors)
                next.appendChild(te::createValueTree(te::IDs::AFM_WARP_ANCHOR, te::IDs::sourceTime, anchor.sourceSeconds,
                    te::IDs::startBeat, anchor.targetBeat), nullptr);
            clip.state.appendChild(next, undo);
        }
    }
    const auto pos = position(clip, rate);
    clip.setPosition(pos);
    const auto origin = pos.getStartOfSource();
    const auto span = [&](SourceFade fade) {
        return SourceFade{(timeAt(clip, fade.start, rate) - origin).inSeconds(), (timeAt(clip, fade.end, rate) - origin).inSeconds()};
    };
    setClipFadeSpans(clip, span(in), span(out), 0);
    std::vector<ClipGainPoint> points;
    for (const auto& point : gain) {
        const auto beat = timeBeat(clip.edit, timeAt(clip, point.frame, rate)) - clip.getStartBeat().inBeats();
        points.push_back({beat, point.db});
    }
    replaceClipGain(clip, points);
}

Timeline originalTimeline(const te::WaveAudioClip& clip, const ValueTree& stack, double rate, const Splices& previous) {
    auto current = Timeline::capture(clip, rate);
    if (previous.empty()) return current;
    const auto baseData = JSON::parse(stack["baseTimeline"].toString());
    const auto appliedData = JSON::parse(stack["appliedTimeline"].toString());
    auto result = current;
    result.transform(inverse(previous), rate);
    if (!baseData.isObject() || !appliedData.isObject()) return result;
    const auto base = Timeline::decode(baseData);
    const auto applied = Timeline::decode(appliedData);
    if (near(applied.first, current.first)) result.first = base.first;
    if (near(applied.last, current.last)) result.last = base.last;
    if (same(applied.in, current.in)) result.in = base.in;
    if (same(applied.out, current.out)) result.out = base.out;
    if (std::ranges::equal(applied.gain, current.gain, [](Point a, Point b) { return same(a, b); })) result.gain = base.gain;
    if (std::ranges::equal(applied.anchors, current.anchors, [](WarpAnchor a, WarpAnchor b) { return same(a, b); }))
        result.anchors = base.anchors;
    return result;
}
}
