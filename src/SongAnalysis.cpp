#include "Harmony.h"
#include "Warp.h"
#include <algorithm>
#include <cmath>

namespace afm {
using namespace juce;
namespace {
te::TimePosition atTime(double seconds) { return te::TimePosition::fromSeconds(seconds); }
te::BeatPosition atBeat(double beats) { return te::BeatPosition::fromBeats(beats); }

struct TempoPlan {
    std::vector<TempoPoint> points;
    std::vector<MeterPoint> meters;
};

std::vector<double> performancePulses(const var& song) {
    std::vector<double> measured;
    for (const auto& point : *song["beats"].getArray()) measured.push_back((double)point["t"]);
    if (measured.size() < 4 || song["models"]["beat"].toString() != "beat-this-small0") return measured;
    std::vector<double> periods;
    for (size_t i = 1; i < measured.size(); ++i) periods.push_back(measured[i] - measured[i - 1]);
    std::vector<double> grid;
    for (size_t i = 0; i < periods.size(); ++i) {
        grid.push_back(measured[i]);
        // Use nearby intervals so a genuine tempo change can move the grid.
        const auto begin = periods.begin() + (i > 4 ? i - 4 : 0);
        const auto end = periods.begin() + std::min(periods.size(), i + 5);
        std::vector<double> context(begin, end);
        auto middle = context.begin() + context.size() / 2;
        std::nth_element(context.begin(), middle, context.end());
        const double ratio = periods[i] / *middle;
        const int pulses = static_cast<int>(std::lround(ratio));
        if (pulses < 2 || pulses > 4 || std::abs(ratio - pulses) > .19) continue;
        for (int p = 1; p < pulses; ++p) grid.push_back(measured[i] + p * periods[i] / pulses);
    }
    grid.push_back(measured.back());
    return grid;
}

std::vector<double> performanceDownbeats(const var& song, const std::vector<double>& grid) {
    std::vector<double> detected;
    for (const auto& point : *song["downbeats"].getArray()) detected.push_back((double)point);
    if (detected.size() < 3 || song["models"]["beat"].toString() != "beat-this-small0") return detected;
    const int count = song["meter"]["num"];
    std::vector<int> phases(static_cast<size_t>(count));
    for (double time : detected) {
        const auto it = std::lower_bound(grid.begin(), grid.end(), time - timelineEpsilon);
        if (it != grid.end() && std::abs(*it - time) < timelineEpsilon) ++phases[(it - grid.begin()) % count];
    }
    const auto phase = std::max_element(phases.begin(), phases.end());
    if (*phase * 3 < static_cast<int>(detected.size()) * 2) return detected;
    std::vector<double> result;
    for (size_t i = phase - phases.begin(); i < grid.size(); i += count) result.push_back(grid[i]);
    return result;
}

TempoPlan followPerformance(const te::Edit& edit, const var& song, double origin, double first, double last) {
    const auto& sequence = edit.tempoSequence.getInternalSequence();
    const auto previous = readTempoPoints(edit.tempoSequence);
    const auto oldMeters = readMeterPoints(edit.tempoSequence);
    const auto grid = performancePulses(song);
    const auto downbeats = performanceDownbeats(song, grid);
    const auto start = std::lower_bound(grid.begin(), grid.end(), first - timelineEpsilon);
    const auto stop = std::upper_bound(start, grid.end(), last + timelineEpsilon);
    const std::vector<double> pulse(start, stop);
    require(pulse.size() >= 2, "A tempo curve requires at least two beats in the selected range");
    const int numerator = song["meter"]["num"], denominator = song["meter"]["den"];
    const double unit = 4. / denominator;
    const auto firstTime = atTime(origin + pulse.front());
    const double firstBeat = sequence.toBeats(firstTime).inBeats();
    const double lastBeat = firstBeat + (pulse.size() - 1) * unit;
    TempoPlan plan;
    for (const auto& point : previous)
        if (point.beat < firstBeat - timelineEpsilon) plan.points.push_back(point);
    if (!plan.points.empty() && plan.points.back().curve == 0)
        plan.points.back().endBpm = sequence.getBpmAt(firstTime);
    for (size_t i = 0; i + 1 < pulse.size(); ++i) {
        const double bpm = 60 * unit / (pulse[i + 1] - pulse[i]);
        require(bpm >= 20 - timelineEpsilon && bpm <= 300 + timelineEpsilon, "Detected intervals exceed the project tempo limits");
        if (i == 0 || std::abs(plan.points.back().bpm - bpm) > 1e-7)
            plan.points.push_back({i == 0 && plan.points.empty() ? 0. : firstBeat + i * unit, bpm, 1.f, {}});
    }
    plan.points.push_back({lastBeat, sequence.getBpmAt(atTime(origin + pulse.back())), 1.f, {}});
    for (const auto& point : previous)
        if (point.beat > lastBeat + timelineEpsilon) plan.points.push_back(point);

    plan.meters = oldMeters;
    const auto downbeat = std::find_if(downbeats.begin(), downbeats.end(), [&](double point) {
        return point >= pulse.front() - timelineEpsilon && point <= pulse.back() + timelineEpsilon;
    });
    if (downbeat != downbeats.end()) {
        const auto at = std::lower_bound(pulse.begin(), pulse.end(), (double)*downbeat - timelineEpsilon);
        const double anchor = firstBeat + std::distance(pulse.begin(), at) * unit;
        plan.meters.erase(std::remove_if(plan.meters.begin(), plan.meters.end(), [&](const MeterPoint& meter) {
            return meter.beat > timelineEpsilon && meter.beat >= anchor - timelineEpsilon && meter.beat <= lastBeat;
        }), plan.meters.end());
        if (anchor <= timelineEpsilon) plan.meters.front() = {0., numerator, denominator, false};
        else plan.meters.push_back({anchor, numerator, denominator, false});
        std::sort(plan.meters.begin(), plan.meters.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    }
    return plan;
}

double nearestPoint(const std::vector<double>& points, double value) {
    const auto next = std::lower_bound(points.begin(), points.end(), value);
    if (next == points.begin()) return next == points.end() ? value : *next;
    if (next == points.end() || value - *std::prev(next) <= *next - value) return *std::prev(next);
    return *next;
}

void replaceChordRange(HarmonyMap& map, const var& result, const te::tempo::Sequence& timeline,
                       double origin, double first, double last, const String& snap) {
    const auto beatAt = [&](double t) { return timeline.toBeats(atTime(origin + t)).inBeats(); };
    const double start = beatAt(first), end = beatAt(last);
    std::vector<HarmonyChord> chords;
    for (auto chord : map.chords) {
        if (chord.end <= start + timelineEpsilon || chord.start >= end - timelineEpsilon) {
            chords.push_back(chord);
            continue;
        }
        const bool split = chord.start < start - timelineEpsilon;
        if (split) {
            auto left = chord;
            left.end = start;
            chords.push_back(left);
        }
        if (chord.end > end + timelineEpsilon) {
            if (split) chord.id = Uuid().toString();
            chord.phase += end - chord.start;
            chord.start = end;
            chords.push_back(chord);
        }
    }
    std::vector<double> snapPoints;
    if (snap == "beat") snapPoints = performancePulses(result);
    if (snap == "bar") snapPoints = performanceDownbeats(result, performancePulses(result));
    for (const auto& row : *result["chords"].getArray()) {
        const double left = row["start"], right = row["end"];
        if (right <= first + timelineEpsilon || left >= last - timelineEpsilon) continue;
        const double begin = left <= first ? start : beatAt(std::clamp(nearestPoint(snapPoints, left), first, last));
        const double finish = right >= last ? end : beatAt(std::clamp(nearestPoint(snapPoints, right), first, last));
        if (finish <= begin + timelineEpsilon) continue;
        HarmonyChord chord{.id = Uuid().toString(), .quality = row["quality"].toString(),
            .start = begin, .end = finish, .root = (int)row["root"]};
        if (!row["bass"].isVoid()) {
            const auto tones = harmonyTones(chord);
            chord.bass = (int)row["bass"];
            const auto tone = std::find(tones.begin(), tones.end(), *chord.bass);
            if (tone != tones.end())
                chord.inversion = static_cast<int>(std::distance(tones.begin(), tone));
        }
        chords.push_back(std::move(chord));
    }
    std::sort(chords.begin(), chords.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    map.chords = std::move(chords);
}

void replaceSongKey(HarmonyMap& map, const var& key, double start, double end) {
    HarmonyKey restore{end, 0, "off"};
    bool hasEnd = false;
    for (const auto& item : map.keys) {
        if (item.beat < end - timelineEpsilon) restore = {end, item.root, item.scale};
        else if (item.beat < end + midiTick - timelineEpsilon) hasEnd = true;
    }
    map.keys.erase(std::remove_if(map.keys.begin(), map.keys.end(), [&](const HarmonyKey& item) {
        return item.beat >= start - timelineEpsilon && item.beat < end - timelineEpsilon;
    }), map.keys.end());
    map.keys.push_back({start, (int)key["root"], key["scale"].toString()});
    if (!hasEnd && end - start >= midiTick) map.keys.push_back(std::move(restore));
    std::sort(map.keys.begin(), map.keys.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
}
}

void Session::previewSong(Job& job) {
    const auto& data = *job.analysis;
    auto& result = job.result;
    const double origin = data.start - data.first;
    const auto grid = performancePulses(result);
    if (grid.size() > static_cast<size_t>(result["beats"].size())) {
        auto tempo = result["tempo"];
        auto* fields = tempo.getDynamicObject();
        const double unit = 4. / (double)result["meter"]["den"];
        const double bpm = 60 * unit * (grid.size() - 1) / (grid.back() - grid.front());
        double minBpm = bpm, maxBpm = bpm;
        Array<var> curve;
        for (size_t i = 0; i < grid.size(); ++i) {
            const auto left = std::min(i, grid.size() - 2);
            const double local = 60 * unit / (grid[left + 1] - grid[left]);
            minBpm = std::min(minBpm, local);
            maxBpm = std::max(maxBpm, local);
            curve.add(object({{"t", grid[i]}, {"bpm", local}}));
        }
        fields->setProperty("bpm", bpm);
        fields->setProperty("stable", maxBpm - minBpm <= .04 * bpm);
        fields->setProperty("curve", curve);
    }
    auto timeline = makeTempoSequence(readTempoPoints(edit->tempoSequence), readMeterPoints(edit->tempoSequence));
    if (data.projectState == edit->state && result["beats"].size() >= 2) {
        try {
            const auto plan = followPerformance(*edit, result, origin, data.first, data.end);
            timeline = makeTempoSequence(plan.points, plan.meters);
        } catch (const std::runtime_error&) {
            // A chord-only preview still works if the detected tempo exceeds project limits.
        }
    }
    const auto beatAt = [&](double t) { return timeline.toBeats(atTime(origin + t)).inBeats(); };
    auto* fields = result.getDynamicObject();
    fields->setProperty("clipId", data.clipId);
    fields->setProperty("range", object({{"start", data.first}, {"end", data.end}}));
    for (const auto& point : *result["beats"].getArray())
        point.getDynamicObject()->setProperty("beat", beatAt((double)point["t"]));
    for (const auto& row : *result["chords"].getArray()) {
        row.getDynamicObject()->setProperty("startBeat", beatAt((double)row["start"]));
        row.getDynamicObject()->setProperty("endBeat", beatAt((double)row["end"]));
    }
}

var Session::executeSongEdit(const String& method, const var& params) {
    Job* job = nullptr;
    const auto id = stringField(params, "jobId");
    for (auto& item : jobs) if (item->id == id) job = item.get();
    require(job && job->analysis && job->analysis->method == "analysis.song", "Song analysis job not found");
    updateJob(*job);
    require(job->collected && (bool)job->result["ok"], "Song analysis has no completed result");
    const auto& data = *job->analysis;
    require(data.projectState == edit->state, "Analysis belongs to another project session; analyze again");
    auto* rows = job->result["chords"].getArray();
    if (method == "analysis.chord_pick") {
        const int index = integerField(params, "index", 0, rows->size() - 1);
        auto& row = rows->getReference(index);
        auto* fields = row.getDynamicObject();
        const auto alternatives = row["alternatives"];
        const int choice = integerField(params, "alternative", 0, alternatives.size() - 1);
        auto next = alternatives.clone();
        next.getArray()->set(choice, object({{"root", row["root"]}, {"quality", row["quality"]},
            {"bass", row["bass"]}, {"confidence", row["confidence"]}}));
        for (const auto* name : {"root", "quality", "bass", "confidence"}) fields->setProperty(name, alternatives[choice][name]);
        fields->setProperty("alternatives", next);
        return row;
    }
    const auto tempo = params.hasProperty("tempo") ? stringField(params, "tempo") : String("none");
    const auto snap = params.hasProperty("snap") ? stringField(params, "snap") : String("none");
    const bool chords = params.hasProperty("chords") && boolField(params, "chords");
    const bool key = params.hasProperty("key") && boolField(params, "key");
    require(tempo == "none" || tempo == "constant" || tempo == "curve", "Choose none, constant or curve for tempo");
    require(snap == "none" || snap == "beat" || snap == "bar", "Choose none, beat or bar for snap");
    require(tempo != "none" || chords || key, "Select tempo, chords or key to apply");
    require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(), "Stop playback before applying song analysis");
    auto* source = dynamic_cast<te::WaveAudioClip*>(clip(data.clipId));
    require(source && source->getCurrentSourceFile() == data.source && data.source.existsAsFile()
        && data.source.getSize() == data.size && data.source.getLastModificationTime().toMilliseconds() == data.modified
        && warpEligibility(*source).isEmpty() && !warpState(*source).isValid(), "Analysis source changed; analyze again");
    const auto position = source->getPosition();
    const double offset = position.offset.inSeconds();
    require(std::abs(offset - (double)data.sourceInfo["offset"]) < 1e-6
        && std::abs(position.getLength().inSeconds() - ((double)data.sourceInfo["end"] - (double)data.sourceInfo["start"])) < 1e-6,
        "Analyzed clip was trimmed; analyze again");
    double origin = position.getStart().inSeconds() - offset;
    double first = data.first, last = data.end;
    if (params.hasProperty("range")) {
        first = numberField(params["range"], "start", data.first, data.end);
        last = numberField(params["range"], "end", first, data.end);
        require(last > first + timelineEpsilon, "Apply range must have positive duration");
    }
    if (key) require(job->result["key"].isObject(), "No reliable key to apply");
    TempoPlan plan{readTempoPoints(edit->tempoSequence), readMeterPoints(edit->tempoSequence)};
    if (tempo == "curve") plan = followPerformance(*edit, job->result, origin, first, last);
    if (tempo == "constant") {
        const double bpm = job->result["tempo"]["bpm"];
        require(bpm >= 20 && bpm <= 300 && job->result["downbeats"].size() > 0, "No reliable tempo and downbeat to apply");
        plan.points = {{0., bpm, 1.f, {}}};
    }
    const auto timeline = makeTempoSequence(plan.points, plan.meters);
    if (tempo == "constant") {
        const double downbeat = job->result["downbeats"][0];
        auto bar = timeline.toBarsAndBeats(atTime(origin + downbeat));
        if (bar.beats.inBeats() > timelineEpsilon) ++bar.bars;
        bar.beats = {};
        origin = timeline.toTime(bar).inSeconds() - downbeat;
        require(origin + offset >= 0 && origin + offset + position.getLength().inSeconds() < te::Edit::getMaximumEditEnd().inSeconds(),
            "Aligning the first downbeat would exceed project time limits");
    }
    auto harmony = readHarmony(*edit);
    if (chords) replaceChordRange(harmony, job->result, timeline, origin, first, last, snap);
    if (key) replaceSongKey(harmony, job->result["key"], timeline.toBeats(atTime(origin + first)).inBeats(),
        timeline.toBeats(atTime(origin + last)).inBeats());
    validateHarmony(harmony, timeline);
    if (tempo != "none") {
        require(plan.points.size() <= maxTimelinePoints && plan.meters.size() <= maxTimelinePoints, "Tempo map would exceed 512 points per lane");
        applyPerformanceTempo(*source, "time", plan.points, plan.meters);
        if (tempo == "constant") {
            const auto begin = atTime(origin + offset);
            source->setPosition({{begin, begin + position.getLength()}, position.offset});
        }
    }
    if (chords || key) applyHarmonyMap(*edit, harmony);
    return object({{"jobId", id}, {"clipId", data.clipId}, {"tempo", tempo}, {"chords", chords}, {"key", key}});
}
}
