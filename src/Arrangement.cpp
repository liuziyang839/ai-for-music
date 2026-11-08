#include "Timeline.h"
#include "Harmony.h"
#include "Warp.h"
#include <limits>
#include <set>

namespace afm {
using namespace juce;
namespace {
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double timeEpsilon = 1.0e-9;
const Identifier markerListType("AFM_MARKERS");
const Identifier markerType("AFM_MARKER");

struct Piece {
    double first, last, destination;
    bool copy;
    double fromSeconds = 0, toSeconds = 0, endSeconds = infinity, destinationEndSeconds = infinity;

    double mapBeat(double beat) const { return destination + (beat - first); }
    double mapTime(double time) const { return time == endSeconds ? destinationEndSeconds : toSeconds + (time - fromSeconds); }
    bool contains(double beat) const { return beat >= first - timelineEpsilon && beat < last - timelineEpsilon; }
};

std::vector<Piece> makePieces(double start, double end, double before, bool copy) {
    std::vector<Piece> pieces;
    double cursor = 0;
    auto add = [&](double first, double last, bool duplicate = false) {
        if (last - first <= timelineEpsilon) return;
        pieces.push_back({first, last, cursor, duplicate});
        cursor += last - first;
    };
    if (copy) {
        add(0, before);
        add(start, end, true);
        add(before, infinity);
    } else if (before < start) {
        add(0, before);
        add(start, end);
        add(before, start);
        add(end, infinity);
    } else {
        add(0, start);
        add(end, before);
        add(start, end);
        add(before, infinity);
    }
    return pieces;
}

template<class Point>
void validateMap(const std::vector<Point>& points, const char* error) {
    require(points.size() <= maxTimelinePoints, "Section edit would exceed the song map point limit");
    for (size_t i = 1; i < points.size(); ++i)
        require(points[i].beat >= points[i - 1].beat + midiTick - timelineEpsilon, error);
}

std::vector<TempoPoint> arrangeTempos(const std::vector<TempoPoint>& points, const std::vector<Piece>& pieces) {
    if (points.size() == 1) return points;
    std::vector<TempoPoint> result;
    for (const auto& piece : pieces) for (size_t i = 0; i < points.size(); ++i) {
        const auto& point = points[i];
        const auto* next = i + 1 < points.size() ? &points[i + 1] : nullptr;
        const auto limit = next ? next->beat : infinity;
        const auto first = std::max(point.beat, piece.first), last = std::min(limit, piece.last);
        if (last - first <= timelineEpsilon) continue;
        auto segment = point;
        segment.beat = piece.mapBeat(first);
        if (next && point.curve == 0.0f) {
            const auto endBpm = point.endBpm.value_or(next->bpm);
            const auto sample = [&](double beat) {
                return std::lerp(point.bpm, endBpm, (beat - point.beat) / (limit - point.beat));
            };
            segment.bpm = sample(first);
            segment.endBpm = sample(last);
        } else if (next && point.curve != 1.0f) {
            require(first == point.beat && last == limit, "A section cut crosses a legacy tempo curve");
            segment.endBpm = point.endBpm.value_or(next->bpm);
        } else if (!next && (std::isfinite(last) || first != point.beat)) {
            segment.curve = 1.0f;
            segment.endBpm.reset();
        }
        if (first != point.beat && segment.curve == 1.0f && !result.empty()
            && result.back().curve == 1.0f && result.back().bpm == segment.bpm) continue;
        result.push_back(segment);
    }
    if (std::isfinite(pieces.back().last) && result.back().endBpm)
        result.push_back({pieces.back().mapBeat(pieces.back().last), *result.back().endBpm, 1.0f, {}});
    for (size_t i = 0; i + 1 < result.size(); ++i)
        if (result[i].endBpm && std::abs(*result[i].endBpm - result[i + 1].bpm) < timelineEpsilon)
            result[i].endBpm.reset();
    validateMap(result, "A section cut is too close to a tempo point");
    return result;
}

double barPhase(double offset, double length) {
    return std::max(0.0, offset - std::floor((offset + timelineEpsilon) / length) * length);
}

std::vector<MeterPoint> arrangeMeters(const std::vector<MeterPoint>& meters, const std::vector<Piece>& pieces) {
    std::vector<MeterPoint> result;
    const auto add = [&](MeterPoint point, bool synthetic) {
        if (synthetic && !result.empty()) {
            auto previous = result.back();
            const auto phase = barPhase(point.beat - previous.beat, previous.barLength());
            previous.beat = point.beat;
            if (phase <= timelineEpsilon && previous == point) return;
        }
        result.push_back(point);
    };
    for (const auto& piece : pieces) {
        const auto next = std::upper_bound(meters.begin(), meters.end(), piece.first + timelineEpsilon,
            [](double beat, const auto& meter) { return beat < meter.beat; });
        const auto& active = *std::prev(next);
        auto inherited = active;
        inherited.beat = piece.destination;
        add(inherited, std::abs(piece.first - active.beat) > timelineEpsilon);
        // A mid-bar cut starts a short bar at the seam. Re-anchor the next
        // original downbeat so the rest of that piece keeps its meter phase.
        const auto phase = barPhase(piece.first - active.beat, active.barLength());
        if (phase > timelineEpsilon) {
            const auto downbeat = piece.first + active.barLength() - phase;
            if (downbeat < piece.last - timelineEpsilon && (next == meters.end() || downbeat < next->beat - timelineEpsilon)) {
                inherited.beat = piece.mapBeat(downbeat);
                add(inherited, true);
            }
        }
        for (auto it = next; it != meters.end() && it->beat < piece.last - timelineEpsilon; ++it) {
            auto moved = *it;
            moved.beat = piece.mapBeat(it->beat);
            add(moved, false);
        }
    }
    validateMap(result, "A section cut is too close to a time signature change");
    return result;
}

HarmonyMap arrangeHarmony(const HarmonyMap& source, const std::vector<Piece>& pieces, bool independent) {
    HarmonyMap result;
    const auto addKey = [&](HarmonyKey key, bool synthetic) {
        const auto& previous = result.keys;
        if (synthetic && (previous.empty() ? key.scale == "off"
            : previous.back().root == key.root && previous.back().scale == key.scale)) return;
        result.keys.push_back(std::move(key));
    };
    for (const auto& piece : pieces) {
        for (const auto& chord : source.chords) {
            const auto first = std::max(chord.start, piece.first), last = std::min(chord.end, piece.last);
            if (last <= first + timelineEpsilon) continue;
            auto moved = chord;
            moved.start = piece.mapBeat(first);
            moved.end = piece.mapBeat(last);
            moved.phase += first - chord.start;
            if (independent || piece.copy || first > chord.start + timelineEpsilon) moved.id = Uuid().toString();
            result.chords.push_back(std::move(moved));
        }
        const auto next = std::upper_bound(source.keys.begin(), source.keys.end(), piece.first + timelineEpsilon,
            [](double beat, const auto& key) { return beat < key.beat; });
        auto inherited = next == source.keys.begin() ? HarmonyKey{0, 0, "off"} : *std::prev(next);
        const auto synthetic = next == source.keys.begin() || std::abs(inherited.beat - piece.first) > timelineEpsilon;
        inherited.beat = piece.destination;
        addKey(inherited, synthetic);
        for (auto it = next; it != source.keys.end() && it->beat < piece.last - timelineEpsilon; ++it) {
            auto moved = *it;
            moved.beat = piece.mapBeat(it->beat);
            addKey(moved, false);
        }
    }
    return result;
}

struct BeatSpan {
    double start, end;
};

std::vector<BeatSpan> mappedSpans(BeatSpan range, const std::vector<Piece>& pieces, bool copies) {
    std::vector<BeatSpan> result;
    for (const auto& piece : pieces) if (piece.copy == copies) {
        const auto start = std::max(range.start, piece.first), end = std::min(range.end, piece.last);
        if (end - start <= timelineEpsilon) continue;
        const BeatSpan mapped{piece.mapBeat(start), piece.mapBeat(end)};
        if (!result.empty() && std::abs(result.back().end - mapped.start) <= timelineEpsilon) result.back().end = mapped.end;
        else result.push_back(mapped);
    }
    return result;
}

double mappedBeat(double beat, const std::vector<Piece>& pieces, bool copy = false) {
    for (const auto& piece : pieces)
        if (piece.copy == copy && piece.contains(beat)) return piece.mapBeat(std::max(beat, piece.first));
    return beat;
}

struct MarkerEdit {
    ValueTree state;
    BeatSpan range;
    String suffix;
    bool create;
};

std::vector<MarkerEdit> arrangeMarkers(ValueTree list, const std::vector<Piece>& pieces, double start, double end) {
    std::vector<MarkerEdit> changes;
    int newCount = 0;
    auto add = [&](ValueTree marker, BeatSpan range, String suffix = {}) {
        const auto create = suffix.isNotEmpty();
        if (create) ++newCount;
        changes.push_back({marker, range, suffix, create});
    };
    for (auto marker : list) if (marker.hasType(markerType)) {
        const double first = marker["startBeat"];
        if (!marker.hasProperty("endBeat")) {
            add(marker, {mappedBeat(first, pieces), infinity});
            for (const auto& piece : pieces) if (piece.copy && piece.contains(first))
                add(marker, {piece.mapBeat(first), infinity}, String::fromUTF8("（副本）"));
            continue;
        }
        const double last = marker["endBeat"];
        auto parts = mappedSpans({first, last}, pieces, false);
        const auto oldStart = mappedBeat(first, pieces);
        int serial = 1;
        for (const auto& part : parts) {
            const bool primary = oldStart >= part.start - timelineEpsilon && oldStart < part.end - timelineEpsilon;
            add(marker, part, primary ? String() : String::fromUTF8("（拆分 ") + String(++serial) + String::fromUTF8("）"));
        }
        if (first >= start - timelineEpsilon && last <= end + timelineEpsilon)
            for (const auto& part : mappedSpans({first, last}, pieces, true))
                add(marker, part, String::fromUTF8("（副本）"));
    }
    require(list.getNumChildren() + newCount <= maxTimelinePoints, "Section edit would exceed the marker limit");
    return changes;
}

constexpr const char* fadeInStart = "AFM_FADE_IN_START";
constexpr const char* fadeInEnd = "AFM_FADE_IN_END";
constexpr const char* fadeOutStart = "AFM_FADE_OUT_START";
constexpr const char* fadeOutEnd = "AFM_FADE_OUT_END";

struct Fade {
    double start = 0, end = 0;
    double length() const { return end - start; }
};

Fade sourceFade(const te::AudioClipBase& clip, const char* first, const char* last, Fade fallback, double edge) {
    if (clip.state.hasProperty(first) && clip.state.hasProperty(last))
        return {(double)clip.state[first] + edge, (double)clip.state[last] + edge};
    return fallback;
}

struct ClipPart {
    const Piece* piece;
    te::ClipPosition position;
    bool trimmed;
    double fadeShift;
};

struct ClipEdit {
    te::Clip::Ptr original;
    std::vector<ClipPart> parts;
    Fade in, out;
};

std::vector<ClipEdit> arrangeClips(const te::Edit& edit, const std::vector<Piece>& pieces,
                                  const te::tempo::Sequence& timeline, bool selectOnly = false) {
    std::vector<ClipEdit> edits;
    for (auto* track : te::getClipTracks(edit)) for (auto* clip : track->getClips()) {
        const auto position = clip->getPosition();
        const auto clipStart = position.getStart().inSeconds(), clipEnd = position.getEnd().inSeconds();
        const auto* audio = dynamic_cast<te::AudioClipBase*>(clip);
        const auto warped = warpState(*clip).isValid();
        const auto musical = !audio || audio->getAutoTempo() || audio->getAutoPitch();
        const auto originBeat = timeBeat(edit, position.getStartOfSource());
        ClipEdit change{clip, {}, {}, {}};
        if (audio) {
            const auto from = position.offset.inSeconds(), to = from + position.getLength().inSeconds();
            change.in = sourceFade(*audio, fadeInStart, fadeInEnd, {from, from + audio->getFadeIn().inSeconds()}, warped ? from : 0);
            change.out = sourceFade(*audio, fadeOutStart, fadeOutEnd, {to - audio->getFadeOut().inSeconds(), to}, warped ? to : 0);
        }
        for (const auto& piece : pieces) {
            const auto first = std::max(clipStart, piece.fromSeconds), last = std::min(clipEnd, piece.endSeconds);
            if (last - first <= timeEpsilon) continue;
            const auto start = te::TimePosition::fromSeconds(piece.mapTime(first));
            const auto end = te::TimePosition::fromSeconds(piece.mapTime(last));
            require(end <= te::Edit::getMaximumEditEnd(), "Section edit exceeds the project time limit");
            require(end - start >= te::Clip::minimumLength, "A section cut is too close to a clip edge");
            auto offset = position.offset + te::TimeDuration::fromSeconds(first - clipStart);
            const bool trimmed = first != clipStart || last != clipEnd;
            if (musical && usesBeatSourceOffset(*clip)) {
                const auto beats = clip->getOffsetInBeats().inBeats() + timeBeat(edit, te::TimePosition::fromSeconds(first)) - clip->getStartBeat().inBeats();
                offset = te::TimeDuration::fromSeconds(beats / timeline.getBeatsPerSecondAt(start).v);
            } else if (musical) {
                const auto newOrigin = te::BeatPosition::fromBeats(originBeat + piece.destination - piece.first);
                offset = start - timeline.toTime(newOrigin);
            }
            if (audio && trimmed) {
                const auto sourceStart = position.offset.inSeconds() + first - clipStart;
                const auto sourceEnd = sourceStart + last - first;
                const auto cutsFade = [&](Fade fade) {
                    return (sourceStart > fade.start + timeEpsilon && sourceStart < fade.end - timeEpsilon)
                        || (sourceEnd > fade.start + timeEpsilon && sourceEnd < fade.end - timeEpsilon);
                };
                require((audio->getFadeInBehaviour() == te::AudioClipBase::gainFade || !cutsFade(change.in))
                    && (audio->getFadeOutBehaviour() == te::AudioClipBase::gainFade || !cutsFade(change.out)),
                    "A section cut crosses a clip speed fade");
            }
            const auto fadeShift = warped ? (offset - position.offset).inSeconds() - (first - clipStart) : 0.0;
            change.parts.push_back({&piece, {{start, end}, offset}, trimmed, fadeShift});
        }
        const auto& parts = change.parts;
        if (selectOnly || (!parts.empty() && (parts.size() > 1 || parts.front().trimmed || parts.front().piece->copy
            || std::abs((parts.front().position.getStart() - position.getStart()).inSeconds()) > timeEpsilon
            || std::abs((parts.front().position.offset - position.offset).inSeconds()) > timeEpsilon)))
            edits.push_back(std::move(change));
    }
    return edits;
}

void setFades(te::AudioClipBase& clip, Fade in, Fade out, double shift) {
    const auto position = clip.getPosition();
    const auto first = position.offset.inSeconds(), last = first + position.getLength().inSeconds();
    auto* undo = clip.getUndoManager();
    const auto warped = warpState(clip).isValid();
    auto set = [&](Fade fade, const char* start, const char* end, bool isIn) {
        fade.start += shift;
        fade.end += shift;
        const auto overlap = std::max(0.0, std::min(fade.end, last) - std::max(fade.start, first));
        const auto native = te::TimeDuration::fromSeconds(overlap);
        if (isIn) clip.setFadeIn(native); else clip.setFadeOut(native);
        const auto edgeShift = isIn ? std::abs(fade.start - first) : std::abs(fade.end - last);
        if (overlap > 0 && (edgeShift > timeEpsilon || overlap < fade.length() - timeEpsilon)) {
            const auto edge = warped ? (isIn ? first : last) : 0.0;
            clip.state.setProperty(start, fade.start - edge, undo);
            clip.state.setProperty(end, fade.end - edge, undo);
        } else {
            clip.state.removeProperty(start, undo);
            clip.state.removeProperty(end, undo);
        }
    };
    clip.setFadeIn({});
    clip.setFadeOut({});
    set(in, fadeInStart, fadeInEnd, true);
    set(out, fadeOutStart, fadeOutEnd, false);
}

struct AutomationPoint {
    double at;
    float value, curve;
    bool generated = false;
    bool operator==(const AutomationPoint&) const = default;
};

struct AutomationEdit {
    te::AutomatableParameter* parameter;
    std::vector<AutomationPoint> points;
};

te::EditPosition automationPosition(bool beats, double value) {
    if (beats) return te::BeatPosition::fromBeats(value);
    return te::TimePosition::fromSeconds(value);
}

std::vector<AutomationEdit> arrangeAutomation(const te::Edit& edit, const std::vector<Piece>& pieces) {
    std::vector<AutomationEdit> changes;
    std::set<te::AutomatableParameter*> seen;
    for (auto* item : te::getAllAutomatableEditItems(edit)) if (item)
        for (auto* parameter : item->getAutomatableParameters()) {
            auto& curve = parameter->getCurve();
            const auto count = curve.getNumPoints();
            if (count == 0 || !seen.insert(parameter).second) continue;
            const bool beats = curve.timeBase == te::AutomationCurve::TimeBase::beats;
            const auto epsilon = beats ? timelineEpsilon : timeEpsilon;
            std::vector<AutomationPoint> old, arranged;
            for (int i = 0; i < count; ++i) {
                const auto point = curve.getPoint(i);
                old.push_back({te::toUnderlying(point.time), point.value, point.curve});
            }
            const auto edge = [&](double at) {
                const auto it = std::lower_bound(old.begin(), old.end(), at - epsilon,
                    [](const auto& point, double value) { return point.at < value; });
                if (it != old.begin() && it != old.end() && it->at > at + epsilon)
                    require(std::prev(it)->curve == 0, "A section cut crosses a curved automation segment");
                return it;
            };
            const auto append = [&](AutomationPoint point) {
                if (!arranged.empty() && std::abs(arranged.back().at - point.at) <= epsilon
                    && arranged.back().value == point.value && (arranged.back().generated || point.generated)) {
                    arranged.back().curve = point.curve;
                    arranged.back().generated = arranged.back().generated && point.generated;
                } else arranged.push_back(point);
            };
            const auto valueAt = [&](double at) {
                return curve.getValueAt(automationPosition(beats, at), parameter->getCurrentExplicitValue());
            };
            for (const auto& piece : pieces) {
                const auto from = beats ? piece.first : piece.fromSeconds;
                const auto to = beats ? piece.last : piece.endSeconds;
                const auto destination = beats ? piece.destination : piece.toSeconds;
                const auto first = edge(from), last = edge(to);
                if (first == old.end() || first->at > from + epsilon) append({destination, valueAt(from), 0, true});
                for (auto it = first; it != last; ++it)
                    append({destination + std::max(0.0, it->at - from), it->value, it->curve});
                if (std::isfinite(to)) {
                    const auto value = last != old.end() && last->at <= to + epsilon ? last->value : valueAt(to);
                    append({beats ? piece.mapBeat(piece.last) : piece.destinationEndSeconds, value, 0, true});
                }
            }
            for (size_t i = arranged.size(); i-- > 0;) {
                const auto& point = arranged[i];
                const bool sameLeft = i == 0 || (arranged[i - 1].curve == 0 && arranged[i - 1].value == point.value);
                const bool sameRight = i + 1 == arranged.size() || arranged[i + 1].value == point.value;
                if (arranged.size() > 1 && point.generated && point.curve == 0 && sameLeft && sameRight)
                    arranged.erase(arranged.begin() + i);
            }
            if (arranged != old) changes.push_back({parameter, std::move(arranged)});
        }
    return changes;
}

void mapPieceTimes(const te::Edit& edit, std::vector<Piece>& pieces, const te::tempo::Sequence& timeline) {
    const auto limit = te::Edit::getMaximumEditEnd().inSeconds();
    for (auto& piece : pieces) {
        piece.fromSeconds = beatTime(edit, piece.first).inSeconds();
        piece.toSeconds = timeline.toTime(te::BeatPosition::fromBeats(piece.destination)).inSeconds();
        require(piece.fromSeconds < limit && piece.toSeconds < limit, "Section edit exceeds the project time limit");
        if (std::isfinite(piece.last)) {
            piece.endSeconds = beatTime(edit, piece.last).inSeconds();
            piece.destinationEndSeconds = timeline.toTime(te::BeatPosition::fromBeats(piece.mapBeat(piece.last))).inSeconds();
            require(std::abs((piece.endSeconds - piece.fromSeconds) - (piece.destinationEndSeconds - piece.toSeconds)) <= 1.0e-6,
                "This section edit would change the duration of a tempo curve");
        }
    }
}

void placeContent(te::Edit& edit, const std::vector<ClipEdit>& clipEdits, const std::vector<AutomationEdit>& automationEdits,
                  const std::vector<TempoPoint>& tempos, const std::vector<MeterPoint>& meters) {
    auto* undo = &edit.getUndoManager();
    struct Placement { te::Clip* clip; const ClipPart& part; const ClipEdit& change; };
    std::vector<Placement> placements;
    for (const auto& change : clipEdits) {
        if (change.parts.empty()) {
            change.original->removeFromParent();
            continue;
        }
        auto* owner = change.original->getParent();
        const auto first = std::min_element(change.parts.begin(), change.parts.end(), [](const auto& a, const auto& b) {
            if (a.piece->copy != b.piece->copy) return !a.piece->copy;
            return a.piece->first < b.piece->first;
        });
        for (const auto& part : change.parts) {
            auto* clip = &part == &*first ? change.original.get()
                : te::insertClipCopy(*owner, te::ClipCopy::fromClip(*change.original).withNewItemID(edit));
            require(clip != nullptr, "Could not create a section clip");
            placements.push_back({clip, part, change});
        }
    }
    if (tempos != readTempoPoints(edit.tempoSequence)) replaceTempoPoints(edit, tempos);
    if (meters != readMeterPoints(edit.tempoSequence)) replaceMeterPoints(edit, meters);
    edit.tempoSequence.updateTempoData();
    for (const auto& [clip, part, change] : placements) {
        clip->setPosition(part.position);
        if (part.trimmed) if (auto* audio = dynamic_cast<te::AudioClipBase*>(clip))
            setFades(*audio, change.in, change.out, part.fadeShift);
    }

    const te::ParameterChangeHandler::Disabler disabler(edit.getParameterChangeHandler());
    for (const auto& change : automationEdits) {
        auto& curve = change.parameter->getCurve();
        const bool beats = curve.timeBase == te::AutomationCurve::TimeBase::beats;
        curve.state.removeAllChildren(undo);
        for (const auto& point : change.points)
            curve.state.addChild(te::AutomationCurve::AutomationPoint(
                automationPosition(beats, point.at), point.value, point.curve).toValueTree(), -1, undo);
        change.parameter->updateStream();
    }
}
}

var compileChainTimeline(te::Edit& edit, const std::vector<ChainOccurrence>& occurrences, bool apply) {
    require(!occurrences.empty(), "Add at least one range to the playback order");
    std::vector<Piece> pieces;
    double beat = 0.0;
    for (const auto& occurrence : occurrences) {
        pieces.push_back({occurrence.sourceStart, occurrence.sourceEnd, beat, false});
        beat += occurrence.sourceEnd - occurrence.sourceStart;
    }
    const auto tempos = arrangeTempos(readTempoPoints(edit.tempoSequence), pieces);
    const auto meters = arrangeMeters(readMeterPoints(edit.tempoSequence), pieces);
    const auto timeline = makeTempoSequence(tempos, meters);
    const auto harmony = arrangeHarmony(readHarmony(edit), pieces, true);
    validateHarmony(harmony, timeline);
    mapPieceTimes(edit, pieces, timeline);
    const auto seconds = pieces.back().destinationEndSeconds;
    require(seconds >= 0.1 && seconds < te::Edit::getMaximumEditEnd().inSeconds(), "Playback order duration exceeds the project limits");

    Array<var> schedule;
    const auto sourceMarkers = edit.state.getChildWithName(markerListType);
    ValueTree targetMarkers(markerListType);
    int markerCount = 0;
    for (size_t i = 0; i < pieces.size(); ++i) {
        const auto& piece = pieces[i];
        const auto& occurrence = occurrences[i];
        schedule.add(object({{"markerId", occurrence.markerId}, {"name", occurrence.name},
            {"step", occurrence.step}, {"repeat", occurrence.repeat}, {"sourceStartBeat", piece.first},
            {"sourceEndBeat", piece.last}, {"startBeat", piece.destination}, {"endBeat", piece.mapBeat(piece.last)},
            {"startSeconds", piece.toSeconds}, {"endSeconds", piece.destinationEndSeconds}}));
        for (const auto& marker : sourceMarkers) if (marker.hasType(markerType)) {
            const double from = marker["startBeat"];
            const auto isRange = marker.hasProperty("endBeat");
            const double start = isRange ? std::max(from, piece.first) : from;
            const double end = isRange ? std::min((double)marker["endBeat"], piece.last) : infinity;
            if (isRange ? end <= start + timelineEpsilon : !piece.contains(from)) continue;
            require(++markerCount <= maxTimelinePoints, "Playback order would exceed the marker limit");
            if (!apply) continue;
            auto copy = marker.createCopy();
            copy.setProperty("id", Uuid().toString(), nullptr);
            copy.setProperty("startBeat", piece.mapBeat(start), nullptr);
            if (isRange) copy.setProperty("endBeat", piece.mapBeat(end), nullptr);
            targetMarkers.appendChild(copy, nullptr);
        }
    }

    const auto clips = arrangeClips(edit, pieces, timeline, true);
    const auto automation = arrangeAutomation(edit, pieces);
    size_t clipCount = 0;
    for (const auto& clip : clips) clipCount += clip.parts.size();
    require(clipCount <= 32768, "Playback order would exceed the clip limit");
    if (apply) {
        placeContent(edit, clips, automation, tempos, meters);
        setHarmony(edit, harmony, nullptr);
        if (sourceMarkers.isValid()) edit.state.removeChild(sourceMarkers, nullptr);
        edit.state.appendChild(targetMarkers, nullptr);
        if (auto punch = edit.state.getChildWithName("AFM_PUNCH"); punch.isValid())
            edit.state.removeChild(punch, nullptr);
        auto& transport = edit.getTransport();
        transport.looping = false;
        transport.setLoopRange({});
        transport.startPosition = te::TimePosition();
        transport.setPosition({});
        settleClipOrder(edit);
    }
    return object({{"occurrences", schedule}, {"endBeat", beat}, {"seconds", seconds},
        {"clipCount", (int)clipCount}, {"automationLanes", (int)automation.size()}, {"markerCount", markerCount}});
}

var Session::executeArrangement(const String& method, const var& p) {
    require(method == "section.preview" || method == "section.apply", "Unknown section command");
    auto& transport = edit->getTransport();
    require(!transport.isPlaying() && !transport.isRecording(), "Stop playback and recording before rearranging sections");
    const auto id = stringField(p, "markerId");
    const auto marker = songMarker(*edit, id);
    require(!marker["endBeat"].isVoid(), "Choose a range marker to rearrange");
    const double start = marker["startBeat"], end = marker["endBeat"];
    require(end - start >= midiTick - timelineEpsilon, "The section must be at least one MIDI tick long");
    const auto operation = stringField(p, "operation");
    require(operation == "move" || operation == "copy", "Section operation must be move or copy");
    const auto copy = operation == "copy";
    const auto before = numberField(p, "beforeBeat", 0, 1000000);
    require(copy || before < start - timelineEpsilon || before > end + timelineEpsilon,
        "Choose an insertion position outside the current section");
    for (auto* track : te::getAudioTracks(*edit)) require(!isFrozenTrack(*track), "Unfreeze tracks before rearranging sections");

    auto& tempo = edit->tempoSequence;
    auto pieces = makePieces(start, end, before, copy);
    const auto oldTempos = readTempoPoints(tempo);
    const auto oldMeters = readMeterPoints(tempo);
    const auto tempos = arrangeTempos(oldTempos, pieces);
    const auto meters = arrangeMeters(oldMeters, pieces);
    const auto timeline = makeTempoSequence(tempos, meters);
    const auto harmony = arrangeHarmony(readHarmony(*edit), pieces, false);
    validateHarmony(harmony, timeline);
    const auto newTime = [&](double beat) { return timeline.toTime(te::BeatPosition::fromBeats(beat)); };
    const auto limit = te::Edit::getMaximumEditEnd();
    mapPieceTimes(*edit, pieces, timeline);
    require(newTime(std::max(tempos.back().beat, meters.back().beat)) < limit, "Section edit exceeds the project time limit");

    auto list = edit->state.getChildWithName(markerListType);
    auto markerEdits = arrangeMarkers(list, pieces, start, end);
    for (const auto& change : markerEdits)
        require(newTime(std::isfinite(change.range.end) ? change.range.end : change.range.start) < limit,
            "Section edit exceeds the project time limit");
    auto clipEdits = arrangeClips(*edit, pieces, timeline);
    auto automationEdits = arrangeAutomation(*edit, pieces);
    int newClips = 0, splitClips = 0, addedMarkers = 0;
    for (const auto& clip : clipEdits) {
        newClips += (int)clip.parts.size() - 1;
        if (std::count_if(clip.parts.begin(), clip.parts.end(), [](const auto& part) { return !part.piece->copy; }) > 1)
            ++splitClips;
    }
    for (const auto& change : markerEdits) if (change.create) ++addedMarkers;

    const auto mapRange = [&](BeatSpan bounds) {
        const auto spans = mappedSpans(bounds, pieces, false);
        return spans.size() == 1 ? spans.front() : bounds;
    };
    const auto oldLoop = transport.getLoopRange();
    const BeatSpan loopBeats{timeBeat(*edit, oldLoop.getStart()), timeBeat(*edit, oldLoop.getEnd())};
    const auto loop = mapRange(loopBeats);
    require(newTime(loop.end) <= limit, "Section edit exceeds the project time limit");
    const auto punch = edit->state.getChildWithName("AFM_PUNCH");
    const auto punchConfig = punchSettings();
    const auto punchRange = mapRange({punchConfig.startBeat, punchConfig.endBeat});
    if (punch.isValid()) require(newTime(punchRange.end) < limit, "Section edit exceeds the project time limit");
    const auto newStart = mappedBeat(start, pieces, copy);
    const auto newEnd = newStart + end - start;
    const auto bar = timeline.toBarsAndBeats(newTime(newStart)).bars + 1;
    auto result = object({{"operation", operation}, {"beforeBeat", before}, {"startBeat", newStart}, {"endBeat", newEnd},
        {"bar", bar}, {"affectedClips", (int)clipEdits.size()}, {"newClips", newClips}, {"splitClips", splitClips},
        {"automationLanes", (int)automationEdits.size()}, {"addedMarkers", addedMarkers}});
    if (method == "section.preview") return result;

    stopTakePreview();
    auto* undo = &edit->getUndoManager();
    placeContent(*edit, clipEdits, automationEdits, tempos, meters);
    setHarmony(*edit, harmony, undo);
    auto resultId = id;
    for (const auto& change : markerEdits) {
        auto state = change.create ? change.state.createCopy() : change.state;
        if (change.create) {
            const auto newId = Uuid().toString();
            const auto name = state["name"].toString().substring(0, 100 - change.suffix.length()) + change.suffix;
            state.setProperty("id", newId, nullptr);
            state.setProperty("name", name, nullptr);
            if (copy && change.state["id"].toString() == id) resultId = newId;
        }
        auto* stateUndo = change.create ? nullptr : undo;
        state.setProperty("startBeat", change.range.start, stateUndo);
        if (std::isfinite(change.range.end)) state.setProperty("endBeat", change.range.end, stateUndo);
        if (change.create) list.addChild(state, -1, undo);
    }
    transport.loopPoint1.setValue(newTime(loop.start), undo);
    transport.loopPoint2.setValue(newTime(loop.end), undo);
    if (punch.isValid()) {
        auto state = punch;
        state.setProperty("startBeat", punchRange.start, undo);
        state.setProperty("endBeat", punchRange.end, undo);
    }
    const auto oldCursor = transport.getPosition(), newCursor = newTime(newStart);
    undo->perform(new CallbackAction([&transport, newCursor] { transport.setPosition(newCursor); },
        [&transport, oldCursor] { transport.setPosition(oldCursor); }));
    result.getDynamicObject()->setProperty("marker", songMarker(*edit, resultId));
    return result;
}
}
