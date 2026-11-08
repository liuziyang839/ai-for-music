#include "ClipFades.h"
#include "Commands.h"
#include "Warp.h"

namespace afm {
using namespace juce;

namespace {
using Curve = te::AudioFadeCurve;
using Audio = te::AudioClipBase;
using Duration = te::TimeDuration;
using Position = te::TimePosition;
constexpr auto tolerance = Duration::fromSeconds(1e-7);
constexpr auto defaultCrossfade = Duration::fromSeconds(0.020);

struct FadeEdge {
    const char* anchorStart;
    const char* anchorEnd;
    const char* milliseconds;
    const char* beat;
    const char* curve;
    const char* range;
};
constexpr FadeEdge in{"AFM_FADE_IN_START", "AFM_FADE_IN_END", "fadeInMs", "fadeInEndBeat", "fadeInCurve", "fadeInRange"};
constexpr FadeEdge out{"AFM_FADE_OUT_START", "AFM_FADE_OUT_END", "fadeOutMs", "fadeOutStartBeat", "fadeOutCurve", "fadeOutRange"};

Curve::Type parseCurve(const String& value) {
    if (value == "linear") return Curve::linear;
    if (value == "equal_power") return Curve::convex;
    if (value == "slow") return Curve::concave;
    if (value == "smooth") return Curve::sCurve;
    throw std::runtime_error("Unknown fade curve");
}

const char* curveName(Curve::Type curve) {
    switch (curve) {
        case Curve::convex: return "equal_power";
        case Curve::concave: return "slow";
        case Curve::sCurve: return "smooth";
        default: return "linear";
    }
}

te::TimeRange fadeRange(const Audio& audio, bool incoming) {
    const auto fade = sourceClipFade(audio, incoming);
    const auto origin = audio.getPosition().getStartOfSource();
    return {origin + Duration::fromSeconds(fade.start), origin + Duration::fromSeconds(fade.end)};
}

void clearFadeAnchors(Audio& audio, const FadeEdge& edge) {
    audio.state.removeProperty(edge.anchorStart, audio.getUndoManager());
    audio.state.removeProperty(edge.anchorEnd, audio.getUndoManager());
}

std::optional<Duration> readLength(Audio& audio, const var& p, const FadeEdge& edge, bool incoming) {
    const auto position = audio.getPosition();
    if (p.hasProperty(edge.beat)) {
        require(!p.hasProperty(edge.milliseconds), "Choose a fade duration or an edge beat");
        const auto time = beatTime(audio.edit, numberField(p, edge.beat, 0, 1000000));
        require(time >= position.getStart() - tolerance && time <= position.getEnd() + tolerance,
                "Fade handle must stay inside the clip");
        return std::clamp(incoming ? time - position.getStart() : position.getEnd() - time,
                          Duration{}, position.getLength());
    }
    if (p.hasProperty(edge.milliseconds))
        return Duration::fromSeconds(numberField(p, edge.milliseconds, 0, position.getLength().inSeconds() * 1000 + 1e-6) / 1000);
    return std::nullopt;
}

void writeLengths(Audio& audio, Duration fadeIn, Duration fadeOut) {
    if (audio.getFadeIn() == fadeIn && audio.getFadeOut() == fadeOut) return;
    // The engine scales the pair if either intermediate length would overrun.
    audio.setFadeIn({});
    audio.setFadeOut(fadeOut);
    audio.setFadeIn(fadeIn);
}

struct SourceBounds {
    Position start, end;
    bool canTrim;
};

SourceBounds sourceBounds(Audio& audio) {
    const auto pos = audio.getPosition();
    const auto anchors = readWarp(warpState(audio));
    if (anchors.size() >= 2 && audio.getCurrentSourceFile().existsAsFile()) {
        const auto origin = audio.getStartBeat().inBeats() - audio.getOffsetInBeats().inBeats();
        return {beatTime(audio.edit, std::max(0.0, origin)), beatTime(audio.edit, origin + anchors.back().targetBeat), true};
    }
    auto* wave = dynamic_cast<te::WaveAudioClip*>(&audio);
    const bool canTrim = !usesBeatSourceOffset(audio);
    if (!wave || !canTrim || wave->isLooping() || wave->hasAnyTakes() || wave->getWarpTime() || wave->isUsingARA()
        || !wave->getCurrentSourceFile().existsAsFile() || wave->getSpeedRatio() <= 0.0)
        return {pos.getStart(), pos.getEnd(), canTrim};
    const auto start = pos.getStartOfSource();
    return {std::max(Position{}, start), start + wave->getSourceLength() / wave->getSpeedRatio(), true};
}

te::ClipPosition setStartWithSourcePhase(Audio& audio, Position start) {
    const auto old = audio.getPosition();
    auto offset = old.offset + (start - old.getStart());
    if (warpState(audio).isValid()) {
        const auto offsetBeats = audio.getOffsetInBeats().inBeats() + timeBeat(audio.edit, start) - audio.getStartBeat().inBeats();
        offset = warpOffsetAt(audio.edit, start, std::max(0.0, offsetBeats));
    }
    return {{start, old.getEnd()}, offset};
}
}

SourceFade sourceClipFade(const Audio& audio, bool incoming) {
    const auto position = audio.getPosition();
    const auto first = position.offset.inSeconds(), last = first + position.getLength().inSeconds();
    const auto& edge = incoming ? in : out;
    if (audio.state.hasProperty(edge.anchorStart) && audio.state.hasProperty(edge.anchorEnd)) {
        const auto origin = warpState(audio).isValid() ? (incoming ? first : last) : 0.0;
        return {(double)audio.state[edge.anchorStart] + origin, (double)audio.state[edge.anchorEnd] + origin};
    }
    return incoming ? SourceFade{first, first + audio.getFadeIn().inSeconds()}
                    : SourceFade{last - audio.getFadeOut().inSeconds(), last};
}

void setClipFadeSpans(Audio& audio, SourceFade fadeIn, SourceFade fadeOut, double shift) {
    const auto position = audio.getPosition();
    const auto first = position.offset.inSeconds(), last = first + position.getLength().inSeconds();
    const auto warped = warpState(audio).isValid();
    const auto set = [&](SourceFade fade, const FadeEdge& edge, bool incoming) {
        fade.start += shift;
        fade.end += shift;
        const auto overlap = std::max(0.0, std::min(fade.end, last) - std::max(fade.start, first));
        const auto native = Duration::fromSeconds(overlap);
        if (incoming) audio.setFadeIn(native); else audio.setFadeOut(native);
        const auto difference = incoming ? std::abs(fade.start - first) : std::abs(fade.end - last);
        if (overlap > 0 && (difference > 1e-9 || overlap < fade.length() - 1e-9)) {
            const auto origin = warped ? (incoming ? first : last) : 0.0;
            audio.state.setProperty(edge.anchorStart, fade.start - origin, audio.getUndoManager());
            audio.state.setProperty(edge.anchorEnd, fade.end - origin, audio.getUndoManager());
        } else clearFadeAnchors(audio, edge);
    };
    audio.setFadeIn({});
    audio.setFadeOut({});
    set(fadeIn, in, true);
    set(fadeOut, out, false);
}

void describeAudioFades(Audio& audio, DynamicObject& item) {
    const auto pos = audio.getPosition();
    const auto describe = [&](const FadeEdge& edge, bool incoming) {
        const auto range = fadeRange(audio, incoming);
        const auto handle = incoming ? range.getEnd() : range.getStart();
        item.setProperty(edge.milliseconds, (incoming ? audio.getFadeIn() : audio.getFadeOut()).inSeconds() * 1000);
        item.setProperty(edge.beat, timeBeat(audio.edit, std::clamp(handle, pos.getStart(), pos.getEnd())));
        item.setProperty(edge.curve, curveName(incoming ? audio.getFadeInType() : audio.getFadeOutType()));
        if (audio.state.hasProperty(edge.anchorStart) && audio.state.hasProperty(edge.anchorEnd))
            item.setProperty(edge.range, object({{"startBeat", timeBeat(audio.edit, range.getStart())},
                                                 {"endBeat", timeBeat(audio.edit, range.getEnd())}}));
    };
    describe(in, true);
    describe(out, false);
    if (audio.getFadeInBehaviour() != Audio::gainFade) item.setProperty("fadeInEditable", false);
    if (audio.getFadeOutBehaviour() != Audio::gainFade) item.setProperty("fadeOutEditable", false);
}

void setAudioClip(Audio& audio, const var& p) {
    const auto gain = p.hasProperty("gainDb") ? std::optional((float)numberField(p, "gainDb", -100, 12)) : std::nullopt;
    const auto fadeIn = readLength(audio, p, in, true), fadeOut = readLength(audio, p, out, false);
    const auto inCurve = p.hasProperty(in.curve) ? std::optional(parseCurve(stringField(p, in.curve))) : std::nullopt;
    const auto outCurve = p.hasProperty(out.curve) ? std::optional(parseCurve(stringField(p, out.curve))) : std::nullopt;
    require(gain || fadeIn || fadeOut || inCurve || outCurve, "Provide gain, a fade length or a fade curve");
    if (fadeIn || fadeOut) {
        const auto first = fadeIn.value_or(audio.getFadeIn()), last = fadeOut.value_or(audio.getFadeOut());
        require((first + last - audio.getPosition().getLength()).inSeconds() <= 1e-9, "Fades cannot overlap inside the clip");
        if (fadeIn) clearFadeAnchors(audio, in);
        if (fadeOut) clearFadeAnchors(audio, out);
        if (audio.getAutoCrossfade()) audio.setAutoCrossfade(false);
        writeLengths(audio, first, last);
    }
    if (inCurve && *inCurve != audio.getFadeInType()) audio.setFadeInType(*inCurve);
    if (outCurve && *outCurve != audio.getFadeOutType()) audio.setFadeOutType(*outCurve);
    if (gain) {
        audio.setGainDB(*gain);
        setTakeCompGain(audio, *gain);
    }
}

var crossfadeClips(te::Clip& first, te::Clip& second, const var& p, bool apply) {
    auto* left = dynamic_cast<Audio*>(&first);
    auto* right = dynamic_cast<Audio*>(&second);
    auto* track = dynamic_cast<te::AudioTrack*>(first.getTrack());
    require(left && right && left != right && track && track == second.getTrack(), "Choose two audio clips on the same track");
    requireEditableClips(*track);
    if (apply) require(!first.edit.getTransport().isRecording(), "Stop recording before editing a crossfade");
    if (left->getPosition().getStart() > right->getPosition().getStart()) std::swap(left, right);
    const auto a = left->getPosition(), b = right->getPosition();
    require(a.getStart() < b.getStart() && a.getEnd() < b.getEnd(), "Crossfade needs two consecutive clips without containment");
    require(a.getEnd() + tolerance >= b.getStart(), "Bring the two clips together before crossfading");
    require(left->getFadeOutBehaviour() == Audio::gainFade && right->getFadeInBehaviour() == Audio::gainFade,
            "Replace the speed fade before crossfading these clips");
    const auto current = std::max(Duration{}, a.getEnd() - b.getStart());
    const auto requested = p.hasProperty("lengthMs") ? Duration::fromSeconds(numberField(p, "lengthMs", 0, 86400000) / 1000)
                                                     : (current > tolerance ? current : defaultCrossfade);
    const auto curve = p.hasProperty("curve") ? parseCurve(stringField(p, "curve")) : Curve::convex;
    require(curve == Curve::linear || curve == Curve::convex, "Choose an equal-gain or equal-power crossfade");
    const auto leftIn = left->getFadeIn(), rightOut = right->getFadeOut();
    const auto pivot = b.getStart() + (a.getEnd() - b.getStart()) * 0.5;
    auto earliest = std::max(a.getStart() + std::max(leftIn, te::Clip::minimumLength), fadeRange(*left, true).getEnd());
    auto latest = std::min({te::Edit::getMaximumEditEnd(), b.getEnd() - std::max(rightOut, te::Clip::minimumLength),
                            fadeRange(*right, false).getStart()});
    for (auto* other : track->getClips()) {
        if (other == left || other == right || !dynamic_cast<Audio*>(other)) continue;
        const auto pos = other->getPosition();
        if (pos.getEnd() <= pivot) earliest = std::max(earliest, pos.getEnd());
        else if (pos.getStart() >= pivot) latest = std::min(latest, pos.getStart());
        else throw std::runtime_error("A third audio clip covers the crossfade junction");
    }
    Position start = b.getStart(), end = a.getEnd();
    if (std::abs((requested - current).inSeconds()) > tolerance.inSeconds() || end < start) {
        const auto incoming = sourceBounds(*right), outgoing = sourceBounds(*left);
        earliest = std::max(earliest, std::min(start, incoming.start));
        latest = std::min(latest, std::max(end, outgoing.end));
        require(earliest <= pivot && latest >= pivot, "Crossfade would overlap another clip or fade");
        const auto headRoom = incoming.canTrim ? pivot - earliest : pivot - start;
        const auto tailRoom = outgoing.canTrim ? latest - pivot : end - pivot;
        const auto headMin = incoming.canTrim ? Duration{} : headRoom;
        const auto tailMin = outgoing.canTrim ? Duration{} : tailRoom;
        require(requested + tolerance >= headMin + tailMin, "This length requires trimming a processed clip edge");
        const auto length = std::clamp(requested, headMin + tailMin, headRoom + tailRoom);
        const auto headMax = std::max(headMin, std::min(headRoom, length - tailMin));
        const auto head = std::clamp(length * 0.5, std::min(headMax, std::max(headMin, length - tailRoom)), headMax);
        start = pivot - head;
        end = start + length;
    }
    const auto length = end - start;
    require(start >= earliest - tolerance && end <= latest + tolerance, "Crossfade would overlap another clip or fade");
    require(end <= te::Edit::getMaximumEditEnd() && start >= Position{}, "Crossfade exceeds the project time limits");
    require(requested == Duration{} ? length == Duration{} : length > tolerance, "The clips need more unused source audio for this crossfade");
    const auto& edit = first.edit;
    if (apply) {
        left->setAutoCrossfade(false);
        right->setAutoCrossfade(false);
        clearFadeAnchors(*left, out);
        clearFadeAnchors(*right, in);
        if (end != a.getEnd()) {
            left->setFadeOut({});
            left->setPosition({{a.getStart(), end}, a.offset});
        }
        if (start != b.getStart()) {
            const auto position = setStartWithSourcePhase(*right, start);
            right->setFadeIn({});
            right->setPosition(position);
        }
        writeLengths(*left, leftIn, length);
        writeLengths(*right, length, rightOut);
        if (left->getFadeOutType() != curve) left->setFadeOutType(curve);
        if (right->getFadeInType() != curve) right->setFadeInType(curve);
    }
    return object({{"leftClipId", left->itemID.toString()}, {"rightClipId", right->itemID.toString()},
        {"startBeat", timeBeat(edit, start)}, {"endBeat", timeBeat(edit, end)},
        {"startSeconds", start.inSeconds()}, {"endSeconds", end.inSeconds()}, {"lengthMs", length.inSeconds() * 1000},
        {"requestedMs", requested.inSeconds() * 1000}, {"curve", curveName(curve)},
        {"clamped", std::abs((length - requested).inSeconds()) > tolerance.inSeconds()}});
}
}
