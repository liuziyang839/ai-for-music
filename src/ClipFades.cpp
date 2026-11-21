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

namespace {
const Identifier gainEnvelopeType{"AFM_CLIP_GAIN_ENVELOPE"};
const Identifier gainPointType{"AFM_CLIP_GAIN_POINT"};
}

std::vector<ClipGainPoint> readClipGain(const Audio& audio) {
    std::vector<ClipGainPoint> points;
    for (auto point : audio.state.getChildWithName(gainEnvelopeType))
        points.push_back({(double)point["beatInClip"], (double)point["gainDb"]});
    return points;
}

void replaceClipGain(Audio& audio, const std::vector<ClipGainPoint>& points) {
    auto* undo = audio.getUndoManager();
    auto envelope = audio.state.getChildWithName(gainEnvelopeType);
    if (envelope.isValid()) audio.state.removeChild(envelope, undo);
    if (points.empty()) return;
    ValueTree next(gainEnvelopeType);
    for (const auto& point : points)
        next.appendChild(te::createValueTree(gainPointType, "beatInClip", point.beat, "gainDb", point.db), nullptr);
    audio.state.appendChild(next, undo);
}

std::vector<ClipGainPoint> sliceClipGain(const std::vector<ClipGainPoint>& points, double first, double last) {
    if (points.empty()) return {};
    auto dbAt = [&](double beat) {
        const auto right = std::lower_bound(points.begin(), points.end(), beat,
            [](auto point, double value) { return point.beat < value; });
        if (right == points.begin()) return right->db;
        if (right == points.end()) return points.back().db;
        const auto& left = *std::prev(right);
        return std::lerp(left.db, right->db, (beat - left.beat) / (right->beat - left.beat));
    };
    std::vector<ClipGainPoint> result{{0, dbAt(first)}};
    for (const auto& point : points)
        if (point.beat > first && point.beat < last)
            result.push_back({point.beat - first, point.db});
    result.push_back({last - first, dbAt(last)});
    return result;
}

void setClipGainEnvelope(Audio& audio, const var& p) {
    auto* entries = p["points"].getArray();
    require(entries && entries->size() <= 10000, "Clip gain points must be an array of at most 10000 points");
    std::vector<ClipGainPoint> points;
    for (const auto& entry : *entries) {
        const auto beat = numberField(entry, "beatInClip", 0, clipLength(audio));
        const auto db = numberField(entry, "gainDb", -120, 48);
        points.push_back({beat, db});
    }
    std::sort(points.begin(), points.end(), [](auto a, auto b) { return a.beat < b.beat; });
    require(std::adjacent_find(points.begin(), points.end(), [](auto a, auto b) { return a.beat == b.beat; }) == points.end(),
        "Clip gain point beats must be unique");
    replaceClipGain(audio, points);
}

void describeAudioFades(Audio& audio, DynamicObject& item) {
    const auto envelope = readClipGain(audio);
    if (!envelope.empty()) {
        Array<var> points;
        for (const auto& point : envelope)
            points.add(object({{"beatInClip", point.beat}, {"gainDb", point.db}}));
        item.setProperty("gainEnvelope", points);
    }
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

static double processNumber(const var& p, const char* key, double lo, double hi, const char* error) {
    const auto v = p[key];
    require((v.isDouble() || v.isInt() || v.isInt64()) && std::isfinite((double)v)
        && (double)v >= lo && (double)v <= hi, error);
    return (double)v;
}
void describeAudioProcess(Audio& audio, DynamicObject& item) {
    item.setProperty("transpose", audio.getPitchChange());
    item.setProperty("reversed", audio.getIsReversed());
    item.setProperty("polarityInverted", (bool)audio.state["AFM_POLARITY"]);
    item.setProperty("channels", audio.state.getProperty("AFM_CHANNELS", "stereo"));
    item.setProperty("pan", audio.getPan());
    item.setProperty("sourceChannels", te::AudioFile(audio.edit.engine, audio.getOriginalFile()).getNumChannels() > 1 ? 2 : 1);
}
var normalizeAudioClip(Audio& audio, const var& p) {
    const auto target = p.hasProperty("targetDb") ? processNumber(p, "targetDb", -24, 0, "targetDb must be between -24 and 0") : -0.1;
    require(!p.hasProperty("mode") || p["mode"].toString() == "peak", "mode must be peak");
    AudioFormatManager formats; formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(audio.getOriginalFile()));
    require(reader != nullptr, "Cannot read audio source");
    auto first = audio.getPosition().offset.inSeconds() * audio.getSpeedRatio();
    auto last = first + audio.getPosition().getLength().inSeconds() * audio.getSpeedRatio();
    if (const auto state = warpState(audio); state.isValid()) {
        const auto map = readWarp(state);
        first = warpSourceAtBeat(map, audio.getOffsetInBeats().inBeats());
        last = warpSourceAtBeat(map, audio.getOffsetInBeats().inBeats() + clipLength(audio));
    }
    if (audio.getIsReversed()) {
        const auto duration = reader->lengthInSamples / reader->sampleRate;
        const auto saved = first; first = duration - last; last = duration - saved;
    }
    const auto start = std::clamp((int64)std::llround(first * reader->sampleRate), (int64)0, reader->lengthInSamples);
    const auto end = std::clamp((int64)std::llround(last * reader->sampleRate), start, reader->lengthInSamples);
    AudioBuffer<float> buffer(2, 65536);
    const auto channels = audio.state.getProperty("AFM_CHANNELS", "stereo").toString();
    float peak = 0;
    for (int64 frame = start; frame < end; frame += buffer.getNumSamples()) {
        const auto n = (int)std::min((int64)buffer.getNumSamples(), end - frame);
        require(reader->read(&buffer, 0, n, frame, true, true), "Cannot read audio source");
        for (int i = 0; i < n; ++i) {
            const auto l = buffer.getSample(0, i), r = buffer.getSample(reader->numChannels > 1 ? 1 : 0, i);
            const auto v = channels == "left" ? std::abs(l) : channels == "right" ? std::abs(r)
                : channels == "mono" ? std::abs((l + r) * 0.5f) : std::max(std::abs(l), std::abs(r));
            if (std::isfinite(v)) peak = std::max(peak, v);
        }
    }
    require(peak > 0, "Cannot normalize a silent clip");
    const auto peakDb = 20.0 * std::log10(peak);
    const auto gain = std::clamp(target - peakDb, -60.0, 24.0);
    audio.setGainDB((float)gain); setTakeCompGain(audio, (float)gain);
    return object({{"gainDb", gain}, {"peakDb", peakDb}});
}

void setAudioClip(Audio& audio, const var& p) {
    // Parse the entire request before making the first undoable mutation.
    const auto transpose = p.hasProperty("transpose") ? std::optional(processNumber(p, "transpose", -24, 24, "transpose must be between -24 and 24 semitones")) : std::nullopt;
    const auto pan = p.hasProperty("pan") ? std::optional(processNumber(p, "pan", -1, 1, "pan must be between -1 and 1")) : std::nullopt;
    const auto reversed = p.hasProperty("reversed") ? std::optional(boolField(p, "reversed")) : std::nullopt;
    const auto polarity = p.hasProperty("polarityInverted") ? std::optional(boolField(p, "polarityInverted")) : std::nullopt;
    const auto channels = p.hasProperty("channels") ? std::optional(p["channels"].toString()) : std::nullopt;
    if (channels) {
        require(*channels == "stereo" || *channels == "left" || *channels == "right" || *channels == "mono" || *channels == "swap", "channels must be stereo, left, right, mono or swap");
        require(*channels == "stereo" || te::AudioFile(audio.edit.engine, audio.getOriginalFile()).getNumChannels() > 1, "This audio file is mono");
    }
    const auto gain = p.hasProperty("gainDb") ? std::optional((float)numberField(p, "gainDb", -100, 12)) : std::nullopt;
    const auto fadeIn = readLength(audio, p, in, true), fadeOut = readLength(audio, p, out, false);
    const auto inCurve = p.hasProperty(in.curve) ? std::optional(parseCurve(stringField(p, in.curve))) : std::nullopt;
    const auto outCurve = p.hasProperty(out.curve) ? std::optional(parseCurve(stringField(p, out.curve))) : std::nullopt;
    require(transpose || pan || reversed || polarity || channels || gain || fadeIn || fadeOut || inCurve || outCurve, "Provide gain, a fade length or a fade curve");
    if (fadeIn || fadeOut) {
        const auto first = fadeIn.value_or(audio.getFadeIn()), last = fadeOut.value_or(audio.getFadeOut());
        require((first + last - audio.getPosition().getLength()).inSeconds() <= 1e-9, "Fades cannot overlap inside the clip");
        if (fadeIn) clearFadeAnchors(audio, in);
        if (fadeOut) clearFadeAnchors(audio, out);
        if (audio.getAutoCrossfade()) audio.setAutoCrossfade(false);
        writeLengths(audio, first, last);
    }
    if (transpose) {
        // Use the same real-time stretcher for playback and export; offline
        // rendering cannot service deferred pitch-proxy timers.
        if (*transpose != 0) audio.setUsesProxy(false);
        if (*transpose != 0 && audio.getTimeStretchMode() == te::TimeStretcher::disabled)
            audio.setTimeStretchMode(te::TimeStretcher::defaultMode);
        audio.setPitchChange((float)(std::round(*transpose * 100.0) / 100.0));
    }
    if (pan) audio.setPan((float)*pan);
    if (reversed) audio.setIsReversed(*reversed);
    if (polarity) audio.state.setProperty("AFM_POLARITY", *polarity, audio.getUndoManager());
    if (channels) audio.state.setProperty("AFM_CHANNELS", *channels, audio.getUndoManager());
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
