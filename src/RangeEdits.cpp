#include "Commands.h"
#include "ClipFades.h"
#include "MultiPattern.h"
#include "Timeline.h"
#include <algorithm>
#include <limits>
#include <set>

namespace afm {
using namespace juce;

namespace {
using Curve = te::AutomationCurve;
constexpr double infinity = std::numeric_limits<double>::infinity();

struct LanePoint {
    double at;
    float value, curve = 0;
    std::optional<Curve::SegmentWindow> window;
};
using Points = std::vector<LanePoint>;

struct LaneSlice {
    String param;
    Points points; // Beats relative to the clipboard start.
};

struct ClipSlice {
    ValueTree state;
    double start, end;
    double originalStart, originalEnd, offsetBeats;
    te::TimeRange sourceTime;
    std::vector<ClipGainPoint> envelope;
};

struct TrackSlice {
    String sourceId;
    int relativeTrack;
    std::vector<ClipSlice> clips;
    std::vector<LaneSlice> lanes;
};

bool contentClip(const te::Clip& clip) {
    return dynamic_cast<const te::AudioClipBase*>(&clip) || dynamic_cast<const te::MidiClip*>(&clip);
}

void requireRangeClip(te::Clip& clip) {
    require(!clip.isGrouped(), "Ungroup the clip before editing its range");
    require(!clip.state.hasProperty(patternProperty) && !clip.state.hasProperty(patternInstanceProperty),
            "Detach the pattern instance before editing its range");
}

double lanePosition(const te::Edit& edit, const Curve& curve, double beat) {
    if (curve.timeBase == Curve::TimeBase::beats) return beat;
    return beatTime(edit, beat).inSeconds();
}

double laneBeat(const te::Edit& edit, const Curve& curve, double at) {
    if (curve.timeBase == Curve::TimeBase::beats) return at;
    return timeBeat(edit, te::TimePosition::fromSeconds(at));
}

Points readLane(const Curve& curve) {
    Points points;
    for (int i = 0; i < curve.getNumPoints(); ++i) {
        const auto p = curve.getPoint(i);
        points.push_back({te::toUnderlying(p.time), p.value, p.curve, Curve::SegmentWindow::read(curve.state.getChild(i))});
    }
    return points;
}

void placePoint(Points& points, LanePoint point) {
    if (!points.empty() && points.back().at == point.at && points.back().value == point.value)
        points.back() = std::move(point);
    else points.push_back(std::move(point));
}

// Capture the right-hand value at the start and the left-hand value at the
// end. Coincident points can express jumps where different slices meet.
Points sliceLane(const Points& points, double start, double end) {
    if (points.empty() || end <= start) return {};
    const auto last = std::isfinite(end) ? end : std::max(start, points.back().at);
    auto right = std::upper_bound(points.begin(), points.end(), start,
        [](double at, const LanePoint& point) { return at < point.at; });
    const auto valueAt = [&](double at) {
        if (right == points.begin()) return right->value;
        const auto& left = *std::prev(right);
        if (right == points.end() || at == left.at) return left.value;
        return Curve::interpolate((at - left.at) / (right->at - left.at), left.value, right->value, left.curve, left.window);
    };
    Points result{{start, valueAt(start)}};
    for (auto at = start; at < last;) {
        const auto next = right == points.end() ? last : std::min(last, right->at);
        auto value = valueAt(next);
        if (right != points.begin() && right != points.end()) {
            const auto& left = *std::prev(right);
            auto& outgoing = result.back();
            outgoing.curve = left.curve;
            if (left.curve != 0) {
                const auto span = right->at - left.at;
                const auto first = (at - left.at) / span, stop = (next - left.at) / span;
                if (left.window || first != 0 || stop != 1)
                    outgoing.window = left.window.value_or(Curve::SegmentWindow{0, 1, left.value, right->value}).slice(first, stop);
                if (next == right->at)
                    value = Curve::interpolate(std::nextafter(stop, first), left.value, right->value, left.curve, left.window);
            }
        }
        placePoint(result, {next, value});
        at = next;
        if (at < end) while (right != points.end() && right->at == at) {
            placePoint(result, {at, right->value});
            ++right;
        }
    }
    return result;
}

void appendLane(Points& result, Points points) {
    for (auto& p : points) placePoint(result, std::move(p));
}

void writeLane(te::AutomatableParameter& param, const Points& points, UndoManager* undo) {
    auto& curve = param.getCurve();
    const te::ParameterChangeHandler::Disabler disabler(param.getEdit().getParameterChangeHandler());
    curve.clear(undo);
    for (const auto& point : points) {
        const te::EditPosition pos = curve.timeBase == Curve::TimeBase::beats
            ? te::EditPosition(te::BeatPosition::fromBeats(point.at))
            : te::EditPosition(te::TimePosition::fromSeconds(point.at));
        const auto i = curve.addPoint(pos, point.value, point.curve, undo);
        if (point.window) {
            auto node = curve.state.getChild(i);
            point.window->write(node, undo);
        }
    }
    param.updateStream();
}

void trimMidiNotes(te::Clip& clip) {
    auto* midi = dynamic_cast<te::MidiClip*>(&clip);
    // Looped clips use event clipping on each playback iteration. Editing
    // their stored phrase here would change every iteration of the loop.
    if (!midi || midi->isLooping()) return;
    const auto start = te::BeatPosition::fromBeats(midi->getOffsetInBeats().inBeats());
    const auto end = start + te::BeatDuration::fromBeats(clipLength(clip));
    auto* undo = midi->getUndoManager();
    const auto trim = [&](te::MidiList& sequence) {
        const auto notes = sequence.getNotes();
        for (auto* note : notes) {
            const auto oldStart = note->getStartBeat(), oldEnd = oldStart + note->getLengthBeats();
            const auto first = std::max(start, oldStart), last = std::min(end, oldEnd);
            if (first >= last) sequence.removeNote(*note, undo);
            else if (first != oldStart || last != oldEnd) {
                note->setStartAndLength(first, last - first, undo);
                note->state.removeProperty("AFM_SPLIT_NOTE", undo);
            }
        }
    };
    const auto takes = midi->getNumTakes(true);
    if (takes == 0) trim(midi->getSequence());
    else for (int i = 0; i < takes; ++i)
        if (auto* sequence = midi->getTakeSequence(i)) trim(*sequence);
}
}

struct RangeClipboard {
    double sourceStart = 0, duration = 0;
    std::vector<TrackSlice> tracks;
};

var Session::executeRange(const String& method, const var& p) {
    require(!edit->getTransport().isRecording(), "Stop recording before range editing");
    const bool paste = method == "range.paste", copy = method == "range.copy", cut = method == "range.cut";
    const bool remove = method == "range.delete" || cut;
    const bool insert = method == "range.insert_silence";
    const bool split = method == "range.split", duplicate = method == "range.duplicate";
    require(paste || copy || remove || insert || split || duplicate, "Unknown range method");

    auto& undo = edit->getUndoManager();
    const auto order = te::getAudioTracks(*edit);
    std::vector<te::AudioTrack*> tracks;
    double start = 0, end = 0;
    const auto maxTime = te::Edit::getMaximumEditEnd();
    const auto validatePosition = [&](double beat) {
        require(beat >= 0 && beatTime(*edit, beat) <= maxTime, "Range edit exceeds the project time limit");
    };

    if (!paste) {
        const auto range = p["range"];
        start = numberField(range, "startBeat", 0, 1000000);
        end = numberField(range, "endBeat", 0, 1000000);
        require(end - start > timelineEpsilon, "Range must have positive length");
        validatePosition(end);
        std::set<te::AudioTrack*> wanted;
        if (range.hasProperty("trackIds") && !(range["trackIds"].isString() && range["trackIds"].toString() == "*")) {
            auto* ids = range["trackIds"].getArray();
            require(ids && ids->size() <= 512, "Range trackIds must be an array or '*'");
            for (const auto& id : *ids) {
                require(id.isString(), "Range trackIds must contain track IDs");
                require(wanted.insert(track(id.toString())).second, "Range track IDs must be unique");
            }
        }
        for (auto* item : order)
            if (wanted.empty() || wanted.contains(item)) tracks.push_back(item);
        require(!tracks.empty(), "No tracks in range");
    }

    const auto capture = [&] {
        auto data = std::make_shared<RangeClipboard>();
        data->sourceStart = start;
        data->duration = end - start;
        const auto base = order.indexOf(tracks.front());
        for (auto* t : tracks) {
            TrackSlice slot{t->itemID.toString(), order.indexOf(t) - base};
            for (auto* c : t->getClips()) if (contentClip(*c)) {
                const auto originalStart = c->getStartBeat().inBeats(), originalEnd = c->getEndBeat().inBeats();
                const auto from = std::max(start, originalStart), to = std::min(end, originalEnd);
                if (to - from <= timelineEpsilon) continue;
                requireRangeClip(*c);
                ClipSlice slice{te::ClipCopy::fromClip(*c).getState(), from, to, originalStart, originalEnd,
                    c->getOffsetInBeats().inBeats(), {beatTime(*edit, from), beatTime(*edit, to)}};
                if (auto* audio = dynamic_cast<te::AudioClipBase*>(c); audio && (from > originalStart || to < originalEnd))
                    slice.envelope = sliceClipGain(readClipGain(*audio), from - originalStart, to - originalStart);
                slot.clips.push_back(std::move(slice));
            }
            for (const auto& target : automationTargets(*t)) {
                auto& curve = target.parameter->getCurve();
                auto chunk = sliceLane(readLane(curve), lanePosition(*edit, curve, start), lanePosition(*edit, curve, end));
                for (auto& pt : chunk) pt.at = laneBeat(*edit, curve, pt.at) - start;
                if (!chunk.empty()) slot.lanes.push_back({target.param, std::move(chunk)});
            }
            data->tracks.push_back(std::move(slot));
        }
        return data;
    };
    const std::shared_ptr<const RangeClipboard> data = paste ? rangeClipboard :
        (copy || cut || duplicate ? capture() : nullptr);
    const auto changeClipboard = [&] {
        const auto previous = rangeClipboard;
        undo.perform(new CallbackAction([this, data] { rangeClipboard = data; },
                                        [this, previous] { rangeClipboard = previous; }));
    };
    if (copy) {
        changeClipboard();
        return true;
    }

    const bool placing = paste || duplicate;
    const bool rippleRight = insert || (paste && p.hasProperty("insert") && boolField(p, "insert"));
    const bool rippleLeft = method == "range.delete" && p.hasProperty("close") && boolField(p, "close");
    if (placing) {
        require(data != nullptr, "Range clipboard is empty");
        start = paste ? numberField(p, "atBeat", 0, 1000000) : end;
        end = start + data->duration;
        validatePosition(end);
    }
    if (paste) {
        const auto base = p.hasProperty("trackId") ? order.indexOf(track(stringField(p, "trackId"))) : -1;
        for (const auto& slot : data->tracks) {
            const auto index = base < 0 ? order.indexOf(track(slot.sourceId)) : base + slot.relativeTrack;
            require(index >= 0 && index < order.size(), "Not enough destination tracks for the range");
            tracks.push_back(order[index]);
        }
    }

    const auto width = end - start;
    const auto splitAt = [&](te::Clip& clip, double beat) -> te::Clip* {
        if (beat <= clip.getStartBeat().inBeats() + timelineEpsilon || beat >= clip.getEndBeat().inBeats() - timelineEpsilon)
            return nullptr;
        const auto response = executeClips("clip.split", object({{"clipId", clip.itemID.toString()}, {"beat", beat}}));
        return this->clip((*response["clipIds"].getArray())[1].toString());
    };
    const auto relocate = [&](te::Clip& clip, double beat) {
        const auto* audio = dynamic_cast<const te::AudioClipBase*>(&clip);
        if (audio && !audio->getAutoTempo() && !audio->getAutoPitch())
            require(beat >= 0 && beatTime(*edit, beat) + clip.getPosition().getLength() <= maxTime,
                    "Range edit exceeds the project time limit");
        else validatePosition(beat + clipLength(clip));
        if (std::abs(beat - clip.getStartBeat().inBeats()) > timelineEpsilon)
            executeClips("clip.move", object({{"clipId", clip.itemID.toString()}, {"startBeat", beat}}));
    };

    // Resolve destination lanes before inserting clips.
    std::vector<std::vector<AutomationTarget>> targetSets;
    for (size_t i = 0; i < tracks.size(); ++i) {
        auto& t = *tracks[i];
        requireEditableClips(t);
        targetSets.push_back(automationTargets(t));
        if (!placing) continue;
        const auto& slot = data->tracks[i];
        require(slot.clips.empty() || !isMixerTrack(t), "Mixer channels do not contain clips");
        for (const auto& lane : slot.lanes)
            require(std::any_of(targetSets.back().begin(), targetSets.back().end(),
                [&](const auto& target) { return target.param == lane.param; }),
                "Destination track has no matching automation parameter: " + lane.param);
    }

    for (size_t i = 0; i < tracks.size(); ++i) {
        auto& t = *tracks[i];
        if (remove || split || rippleRight) {
            te::Clip::Array existing;
            for (auto* c : t.getClips()) if (contentClip(*c)) existing.add(c);
            for (auto* c : existing) {
                const auto first = c->getStartBeat().inBeats(), last = c->getEndBeat().inBeats();
                if (last <= start + timelineEpsilon || (!rippleLeft && !rippleRight && first >= end - timelineEpsilon))
                    continue;
                if (split && first >= start - timelineEpsilon && last <= end + timelineEpsilon) continue;
                requireRangeClip(*c);
                auto* middle = c;
                if (auto* right = splitAt(*c, start)) {
                    trimMidiNotes(*c);
                    middle = right;
                }
                auto* tail = rippleRight ? nullptr : splitAt(*middle, end);
                if (tail) trimMidiNotes(*tail);
                if (middle != c || tail) trimMidiNotes(*middle);
                if (rippleRight) {
                    if (middle->getStartBeat().inBeats() >= start - timelineEpsilon)
                        relocate(*middle, middle->getStartBeat().inBeats() + width);
                } else if (remove) {
                    const auto middleStart = middle->getStartBeat().inBeats();
                    if (middleStart < end - timelineEpsilon && middleStart >= start - timelineEpsilon)
                        middle->removeFromParent();
                    if (rippleLeft) {
                        auto* moved = tail ? tail : (first >= end - timelineEpsilon ? c : nullptr);
                        if (moved) relocate(*moved, moved->getStartBeat().inBeats() - width);
                    }
                }
            }
        }

        if (placing) for (const auto& item : data->tracks[i].clips) {
            auto* c = te::insertClipCopy(t, te::ClipCopy::fromClipboardState(item.state, false).withNewItemID(*edit));
            require(c != nullptr, "Could not paste range clip");
            auto first = item.start, last = item.end;
            const auto* audio = dynamic_cast<const te::AudioClipBase*>(c);
            if (audio && !audio->getAutoTempo() && !audio->getAutoPitch()) {
                // The clipboard excerpt retains its source samples even if
                // the tempo map has changed since it was copied.
                first = timeBeat(*edit, item.sourceTime.getStart());
                last = timeBeat(*edit, item.sourceTime.getEnd());
            } else if (std::abs(c->getStartBeat().inBeats() - item.originalStart) > timelineEpsilon
                       || std::abs(c->getEndBeat().inBeats() - item.originalEnd) > timelineEpsilon
                       || std::abs(c->getOffsetInBeats().inBeats() - item.offsetBeats) > timelineEpsilon) {
                const auto time = beatTime(*edit, item.originalStart);
                const auto offset = usesBeatSourceOffset(*c)
                    ? te::TimeDuration::fromSeconds(item.offsetBeats / edit->tempoSequence.getBeatsPerSecondAt(time))
                    : time - beatTime(*edit, item.originalStart - item.offsetBeats);
                c->setPosition({{time, beatTime(*edit, item.originalEnd)}, offset});
            }
            if (auto* right = splitAt(*c, first)) {
                c->removeFromParent();
                c = right;
            }
            if (auto* right = splitAt(*c, last)) right->removeFromParent();
            if (item.start > item.originalStart || item.end < item.originalEnd) {
                trimMidiNotes(*c);
                if (!item.envelope.empty() && (std::abs(first - item.start) > timelineEpsilon || std::abs(last - item.end) > timelineEpsilon))
                    if (auto* cropped = dynamic_cast<te::AudioClipBase*>(c)) replaceClipGain(*cropped, item.envelope);
            }
            c->state.removeProperty("AFM_SPLIT_STREAM", &undo);
            if (auto* midi = dynamic_cast<te::MidiClip*>(c)) for (auto event : midi->getSequence().state) {
                event.removeProperty("AFM_SPLIT_NOTE", &undo);
                event.removeProperty("AFM_SPLIT_EVENT", &undo);
                if (event.hasProperty("AFM_MERGE_STREAM")) event.setProperty("AFM_MERGE_STREAM",
                    event["AFM_MERGE_STREAM"].toString() + "/" + c->itemID.toString(), &undo);
            }
            relocate(*c, start + item.start - data->sourceStart);
        }

        if (split) continue;
        for (const auto& target : targetSets[i]) {
            auto& curve = target.parameter->getCurve();
            auto old = readLane(curve);
            const LaneSlice* incoming = nullptr;
            if (placing) for (const auto& lane : data->tracks[i].lanes)
                if (lane.param == target.param) incoming = &lane;
            if ((old.empty() || (placing && !rippleRight)) && !incoming) continue;
            const auto before = lanePosition(*edit, curve, start);
            const auto after = lanePosition(*edit, curve, end);
            const auto shift = [&](Points chunk, double by) {
                if (by != 0) for (auto& point : chunk)
                    point.at = lanePosition(*edit, curve, std::max(0.0, laneBeat(*edit, curve, point.at) + by));
                return chunk;
            };
            if (old.empty()) old.push_back({before, target.parameter->getCurrentExplicitValue()});
            auto result = sliceLane(old, 0, before);
            const auto rest = rippleRight ? before : after;
            if (!incoming && !rippleLeft) {
                const auto boundary = sliceLane(old, before, infinity).front().value;
                placePoint(result, {before, boundary});
                placePoint(result, {after, boundary});
            }
            if (incoming) {
                auto pasted = incoming->points;
                for (auto& pt : pasted) pt.at = lanePosition(*edit, curve, start + pt.at);
                appendLane(result, std::move(pasted));
            }
            appendLane(result, shift(sliceLane(old, rest, infinity), rippleRight ? width : rippleLeft ? -width : 0));
            for (const auto& point : result) validatePosition(laneBeat(*edit, curve, point.at));
            writeLane(*target.parameter, result, &undo);
        }
    }
    if (cut) changeClipboard();
    return true;
}
}
