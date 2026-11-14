#include "Commands.h"
#include "Warp.h"

namespace afm {
using namespace juce;

WarpMap readWarp(const ValueTree& state) {
    WarpMap anchors;
    for (const auto& anchor : state)
        anchors.push_back({(double)anchor[te::IDs::sourceTime], (double)anchor[te::IDs::startBeat]});
    return anchors;
}

static double mapPosition(const WarpMap& anchors, double position, double WarpAnchor::*from, double WarpAnchor::*to) {
    auto upper = std::upper_bound(anchors.begin() + 1, anchors.end() - 1, position,
        [from](double value, const WarpAnchor& anchor) { return value < anchor.*from; });
    const auto& right = *upper;
    const auto& left = *std::prev(upper);
    const auto fraction = (position - left.*from) / (right.*from - left.*from);
    return left.*to + fraction * (right.*to - left.*to);
}

double warpBeatAtSource(const WarpMap& anchors, double source) {
    return mapPosition(anchors, source, &WarpAnchor::sourceSeconds, &WarpAnchor::targetBeat);
}
double warpSourceAtBeat(const WarpMap& anchors, double beat) {
    return mapPosition(anchors, beat, &WarpAnchor::targetBeat, &WarpAnchor::sourceSeconds);
}
te::TimeDuration warpOffsetAt(const te::Edit& edit, te::TimePosition start, double offsetBeats) {
    return te::TimeDuration::fromSeconds(offsetBeats / edit.tempoSequence.getBeatsPerSecondAt(start));
}

namespace {
constexpr double epsilon = 1e-7;
constexpr double minSourceBpm = 10.0, maxSourceBpm = 600.0;
constexpr double maxBeat = 1000000.0;
}

bool warpSegmentFits(WarpAnchor from, WarpAnchor to, double sampleRate) {
    const auto seconds = to.sourceSeconds - from.sourceSeconds;
    const auto beats = to.targetBeat - from.targetBeat;
    if (seconds * sampleRate < 1 - epsilon || beats < 0.001 - epsilon) return false;
    const auto bpm = 60 * beats / seconds;
    return bpm >= minSourceBpm - epsilon && bpm <= maxSourceBpm + epsilon;
}

String warpEligibility(const te::Clip& clip) {
    const auto* wave = dynamic_cast<const te::WaveAudioClip*>(&clip);
    if (!wave || takeStack(clip).isValid() || wave->hasAnyTakes())
        return "Warp needs an individual audio clip. Bounce the take comp first.";
    if (const auto* track = dynamic_cast<const te::AudioTrack*>(clip.getTrack()); track && isFrozenTrack(*track))
        return "Unfreeze the track to edit Warp";
    if (wave->getIsReversed() || wave->isLooping() || wave->effectsEnabled() || wave->isUsingARA()
        || wave->getAutoPitch() || wave->getWarpTime() || std::abs(wave->getSpeedRatio() - 1) > epsilon
        || wave->getPitchChange() != 0 || wave->getTransposeSemiTones(false) != 0
        || wave->getFadeInBehaviour() != te::AudioClipBase::gainFade
        || wave->getFadeOutBehaviour() != te::AudioClipBase::gainFade
        || (wave->getAutoTempo() && !warpState(clip).isValid()))
        return "Warp needs a forward audio clip with no existing time or pitch processing";
    return {};
}

namespace {
var describeWarp(const te::Clip& clip) {
    const auto state = warpState(clip);
    const auto anchors = readWarp(state);
    const auto pos = clip.getPosition();
    const auto length = clipLength(clip);
    const auto offset = state.isValid() ? clip.getOffsetInBeats().inBeats() : 0.0;
    const auto* wave = dynamic_cast<const te::WaveAudioClip*>(&clip);
    const auto duration = wave ? te::AudioFile(clip.edit.engine, clip.getCurrentSourceFile()).getLength() : 0.0;
    auto reason = warpEligibility(clip);
    if (reason.isEmpty() && duration <= 0) reason = "Audio source is unavailable";
    Array<var> result;
    for (const auto& anchor : anchors)
        result.add(object({{"sourceSeconds", anchor.sourceSeconds}, {"targetBeat", anchor.targetBeat}}));
    return object({{"clipId", clip.itemID.toString()}, {"enabled", state.isValid()}, {"available", reason.isEmpty()},
        {"reason", reason}, {"sourceDuration", duration}, {"startBeat", clip.getStartBeat().inBeats()},
        {"lengthBeats", length}, {"offsetBeats", offset}, {"anchors", result},
        {"sourceStart", anchors.size() >= 2 ? warpSourceAtBeat(anchors, offset) : pos.offset.inSeconds()},
        {"sourceEnd", anchors.size() >= 2 ? warpSourceAtBeat(anchors, offset + length) : (pos.offset + pos.getLength()).inSeconds()}});
}

void validateWarp(const WarpMap& anchors, double sampleRate) {
    require(anchors.front() == WarpAnchor{0, 0}, "The first Warp anchor is fixed at source 0, beat 0");
    for (size_t i = 1; i < anchors.size(); ++i) {
        const auto seconds = anchors[i].sourceSeconds - anchors[i - 1].sourceSeconds;
        const auto beats = anchors[i].targetBeat - anchors[i - 1].targetBeat;
        require(seconds * sampleRate >= 1 - epsilon && beats >= 0.001 - epsilon,
            "Warp anchors must advance in both source time and target beats");
        require(warpSegmentFits(anchors[i - 1], anchors[i], sampleRate), "Warp segment tempo must be between 10 and 600 BPM");
    }
}

void replaceWarp(te::WaveAudioClip& clip, const ValueTree& previous, const WarpMap& anchors, int previousSync = 0) {
    auto* undo = clip.getUndoManager();
    if (previous.isValid()) clip.state.removeChild(previous, undo);
    if (!anchors.empty()) {
        auto state = te::createValueTree(te::IDs::AFM_WARP, "version", Uuid().toString(), "previousSync", previousSync);
        for (const auto& anchor : anchors)
            state.appendChild(te::createValueTree(te::IDs::AFM_WARP_ANCHOR, te::IDs::sourceTime, anchor.sourceSeconds,
                te::IDs::startBeat, anchor.targetBeat), nullptr);
        clip.state.appendChild(state, undo);
    }
}

// The split-fade envelope is stored in source seconds on ordinary clips.
// On warped clips it stays relative to the corresponding audible edge.
void convertFadeAnchors(te::WaveAudioClip& clip, te::ClipPosition position, bool toWarp) {
    const auto adjust = [&](const char* key, double edge) {
        if (clip.state.hasProperty(key))
            clip.state.setProperty(key, (double)clip.state[key] + (toWarp ? -edge : edge), clip.getUndoManager());
    };
    const auto left = position.offset.inSeconds(), right = left + position.getLength().inSeconds();
    adjust("AFM_FADE_IN_START", left);
    adjust("AFM_FADE_IN_END", left);
    adjust("AFM_FADE_OUT_START", right);
    adjust("AFM_FADE_OUT_END", right);
}

void setWarpedWindow(te::WaveAudioClip& clip, const WarpMap& anchors, double sourceStart, double sourceEnd) {
    const auto offset = warpBeatAtSource(anchors, sourceStart);
    const auto length = warpBeatAtSource(anchors, sourceEnd) - offset;
    const auto start = clip.getPosition().getStart();
    const auto end = beatTime(clip.edit, clip.getStartBeat().inBeats() + length);
    require(end <= te::Edit::getMaximumEditEnd() && end - start >= te::Clip::minimumLength,
        "Warp would place the clip outside the project time limits");
    clip.setPosition({{start, end}, warpOffsetAt(clip.edit, start, offset)});
}
}

var Session::executeWarp(const String& method, const var& p) {
    auto* c = clip(stringField(p, "clipId"));
    require(dynamic_cast<te::AudioClipBase*>(c) != nullptr, "Audio clip required");
    if (method == "warp.get") return describeWarp(*c);
    require(!edit->getTransport().isRecording(), "Stop recording before changing Warp");
    const auto reason = warpEligibility(*c);
    require(reason.isEmpty(), reason);
    auto& wave = *static_cast<te::WaveAudioClip*>(c);
    const auto state = warpState(wave);
    const auto old = readWarp(state);
    const auto pos = wave.getPosition();
    const auto offset = wave.getOffsetInBeats().inBeats();
    const auto length = clipLength(wave);
    const auto sourceStart = old.size() >= 2 ? warpSourceAtBeat(old, offset) : pos.offset.inSeconds();
    const auto sourceEnd = old.size() >= 2 ? warpSourceAtBeat(old, offset + length) : (pos.offset + pos.getLength()).inSeconds();
    if (method == "warp.disable") {
        require(old.size() >= 2, "Warp is not enabled");
        const auto end = pos.getStart() + te::TimeDuration::fromSeconds(sourceEnd - sourceStart);
        require(end <= te::Edit::getMaximumEditEnd() && end - pos.getStart() >= te::Clip::minimumLength,
            "Disabling Warp would place the clip outside the project time limits");
        stopTakePreview();
        wave.setPosition({{pos.getStart(), end}, te::TimeDuration::fromSeconds(sourceStart)});
        convertFadeAnchors(wave, wave.getPosition(), false);
        wave.setAutoTempo(false);
        wave.setSyncType((te::Clip::SyncType)(int)state["previousSync"]);
        replaceWarp(wave, state, {});
        return describeWarp(wave);
    }

    const auto info = te::AudioFile(engine, wave.getCurrentSourceFile()).getInfo();
    const auto duration = info.getLengthInSeconds();
    require(info.sampleRate > 0 && duration > 0, "Audio source is unavailable");
    WarpMap anchors;
    if (method == "warp.enable") {
        require(!state.isValid(), "Warp is already enabled");
        const auto bpm = p.hasProperty("sourceBpm") ? numberField(p, "sourceBpm", minSourceBpm, maxSourceBpm)
            : 60 * length / (sourceEnd - sourceStart);
        anchors = {{0, 0}, {duration, duration * bpm / 60}};
    } else if (method == "warp.set") {
        require(old.size() >= 2, "Enable Warp before editing anchors");
        const auto* items = p["anchors"].getArray();
        require(items && items->size() >= 2 && items->size() <= maxWarpAnchors, "Use 2 to 4098 Warp anchors");
        for (const auto& item : *items)
            anchors.push_back({numberField(item, "sourceSeconds", 0, duration + epsilon),
                numberField(item, "targetBeat", 0, maxBeat)});
        require(std::abs(anchors.back().sourceSeconds - duration) <= epsilon, "The final anchor must use the end of the source");
        anchors.back().sourceSeconds = duration;
    } else throw std::runtime_error("Unknown Warp command");
    validateWarp(anchors, info.sampleRate);
    if (anchors != old) {
        stopTakePreview();
        setWarpedWindow(wave, anchors, sourceStart, sourceEnd);
        const auto previousSync = state.isValid() ? (int)state["previousSync"] : (int)wave.getSyncType();
        if (!state.isValid()) convertFadeAnchors(wave, pos, true);
        wave.setSyncType(te::Clip::syncBarsBeats);
        wave.setAutoTempo(true);
        replaceWarp(wave, state, anchors, previousSync);
    }
    return describeWarp(wave);
}
}
