#include "AiPlayerContext.h"
#include "AudioTransients.h"
#include "Commands.h"
#include "Groove.h"
#include "Harmony.h"
#include "MidiTools.h"
#include "Timeline.h"
#include "TransientEdits.h"

namespace afm {
using namespace juce;
namespace {
players::Chord convertChord(const HarmonyChord& chord, double first, double last) {
    return {std::max(first, chord.start), std::min(last, chord.end), chord.root,
            chord.bass.value_or(chord.root), harmonyTones(chord)};
}

players::Chord defaultChord(const te::Edit& edit, double first, double last) {
    const auto key = midiEditorSettings(edit);
    const int root = key["root"];
    const auto mode = key["mode"].toString() == "off" ? String("major") : key["mode"].toString();
    std::vector<int> scale;
    for (const auto pitch : midiScalePitches(root, mode)) if (pitch >= root && pitch < root + 12) scale.push_back(pitch - root);
    require(scale.size() >= 5, "Player default progression requires a project scale");
    const auto degree = std::array{0, 5, 3, 4}[(size_t)((int64)std::floor(first / 4) % 4)] % scale.size();
    std::vector<int> tones;
    for (const auto step : {0, 2, 4}) tones.push_back((root + scale[(degree + step) % scale.size()]) % 12);
    return {first, last, tones[0], tones[0], tones};
}

std::optional<HarmonyChord> detectedChord(te::Edit& edit, double first, double last) {
    std::vector<int> pitches;
    for (auto* track : te::getAudioTracks(edit)) for (auto* item : track->getClips()) {
        auto* midi = dynamic_cast<te::MidiClip*>(item);
        if (!midi || !(bool)item->state["AFM_DETECTED_HARMONY"] || item->isMuted()) continue;
        const auto origin = item->getStartBeat().inBeats();
        for (const auto& note : visibleNotes(*midi)) {
            const auto at = origin + (double)note["startBeat"];
            const auto end = at + (double)note["lengthBeats"];
            if (at < std::min(last, first + 1.) && end > first + timelineEpsilon) pitches.push_back((int)note["pitch"]);
        }
    }
    return detectHarmonyChord(pitches, first, last);
}

te::Clip* referenceClip(te::AudioTrack& track, double beat) {
    te::Clip* first = nullptr;
    for (auto* clip : track.getClips()) {
        if (clip->isMuted()) continue;
        if (!first || clip->getStartBeat() < first->getStartBeat()) first = clip;
        if (clip->getStartBeat().inBeats() <= beat + timelineEpsilon && clip->getEndBeat().inBeats() > beat + timelineEpsilon) return clip;
    }
    return first;
}

players::Groove capturedGroove(Session& session, te::Clip& source,
    std::map<String, std::pair<String, players::Groove>>& cache) {
    const auto id = source.itemID.toString();
    auto key = source.state.toXmlString();
    if (!dynamic_cast<te::MidiClip*>(&source)) key += transientSourceVersion(source.getCurrentSourceFile());
    if (const auto found = cache.find(id); found != cache.end() && found->second.first == key) return found->second.second;
    if (auto* midi = dynamic_cast<te::MidiClip*>(&source)) {
        const auto captured = capturePlayerMidiGroove(*midi, .25, std::clamp((int)std::ceil(clipLength(source) / .25), 1, 256));
        players::Groove groove;
        groove.grid = captured.grid;
        groove.origin = source.getStartBeat().inBeats();
        for (const auto& cell : captured.cells) groove.cells.push_back(cell
            ? players::GrooveCell{cell->offset, cell->velocity ? *cell->velocity - captured.meanVelocity : 0., true} : players::GrooveCell{});
        if (cache.size() > 512) cache.clear();
        cache[id] = {key, groove};
        return groove;
    }
    auto params = object({{"clipId", id}, {"name", "Player groove " + Uuid().toString()}, {"grid", .25},
        {"stepCount", std::clamp((int)std::ceil(clipLength(source) / .25), 1, 256)}});
    if (!dynamic_cast<te::MidiClip*>(&source)) {
        const TransientSource audio(source);
        const auto file = audio.file;
        const auto rate = audio.info.sampleRate;
        const auto first = (int64)std::llround(std::max(0., audio.first()) * rate);
        const auto end = (int64)std::llround(std::min(audio.duration, audio.last()) * rate);
        require(end - first <= rate * 600, "Player groove audio can be at most 600 seconds");
        auto task = std::async(std::launch::async, [=] { return TransientAnalysis::inspectBlocking(file, rate, first, end, .7, 35); });
        const auto result = task.get();
        require(result["markers"].size() > 0, "参考音频没有可提取的起音");
        params.getDynamicObject()->setProperty("audio", object({{"sourceVersion", audio.version()}, {"hits", result["markers"]}}));
    }
    const auto capture = session.execute("groove.capture_preview", params);
    players::Groove groove;
    groove.grid = capture["grid"];
    groove.origin = source.getStartBeat().inBeats();
    groove.cells.resize((size_t)(int)capture["stepCount"]);
    double sum = 0;
    int count = 0;
    for (const auto& cell : *capture["cells"].getArray()) if (!cell["velocity"].isVoid()) { sum += (int)cell["velocity"]; ++count; }
    const auto mean = count > 0 ? sum / count : 0.;
    for (const auto& cell : *capture["cells"].getArray())
        groove.cells[(size_t)(int)cell["index"]] = {(double)cell["offset"], cell["velocity"].isVoid() ? 0. : (int)cell["velocity"] - mean, true};
    cache[id] = {key, groove};
    return groove;
}

players::Groove projectGroove(te::Edit& edit, const String& id) {
    const auto source = readGroove(edit, id);
    players::Groove groove;
    groove.grid = source.grid;
    for (const auto& cell : source.cells)
        groove.cells.push_back(cell ? players::GrooveCell{cell->offset, cell->velocity ? *cell->velocity - source.meanVelocity : 0., true}
                                   : players::GrooveCell{});
    return groove;
}

void collectKicks(te::AudioTrack& track, players::Bar& bar) {
    for (const auto& archived : frozenSource(track)) {
        const auto player = archived.getChildWithName(playerType);
        if (!player.isValid() || readPlayerSettings(player).engine.kind != players::Kind::drummer) continue;
        const auto origin = (double)player["originBeat"];
        for (const auto& note : archived.getChildWithName(te::IDs::SEQUENCE)) {
            const auto at = origin + (double)note[te::IDs::b];
            if (((int)note[te::IDs::p] == 36 || (int)note[te::IDs::p] == 35) && at >= bar.start - timelineEpsilon && at < bar.end - timelineEpsilon)
                bar.kicks.push_back(at);
        }
    }
    for (auto* item : track.getClips()) {
        auto* midi = dynamic_cast<te::MidiClip*>(item);
        if (!midi || midi->isMuted()) continue;
        const auto origin = item->getStartBeat().inBeats();
        for (const auto& note : visibleNotes(*midi)) {
            const auto at = origin + (double)note["startBeat"];
            if (((int)note["pitch"] == 36 || (int)note["pitch"] == 35) && at >= bar.start - timelineEpsilon && at < bar.end - timelineEpsilon)
                bar.kicks.push_back(at);
        }
    }
    std::sort(bar.kicks.begin(), bar.kicks.end());
    bar.kicks.erase(std::unique(bar.kicks.begin(), bar.kicks.end()), bar.kicks.end());
}

String automaticKickTrack(Session& session) {
    for (auto* track : te::getAudioTracks(*session.edit)) {
        for (auto* clip : track->getClips()) {
            const auto player = clip->state.getChildWithName(playerType);
            if (player.isValid() && readPlayerSettings(player).engine.kind == players::Kind::drummer) return track->itemID.toString();
        }
        for (const auto& archived : frozenSource(*track)) {
            const auto player = archived.getChildWithName(playerType);
            if (player.isValid() && readPlayerSettings(player).engine.kind == players::Kind::drummer) return track->itemID.toString();
        }
    }
    return {};
}
using DependencyGraph = std::map<String, std::set<String>>;
void addDependencies(DependencyGraph& graph, Session& session, const String& id, const PlayerSettings& settings) {
    auto& dependencies = graph[id];
    if (settings.grooveTrackId.isNotEmpty()) dependencies.insert(settings.grooveTrackId);
    if (settings.engine.kind == players::Kind::bass && settings.engine.followKick) {
        const auto kick = settings.kickTrackId.isNotEmpty() ? settings.kickTrackId : automaticKickTrack(session);
        if (kick.isNotEmpty()) dependencies.insert(kick);
    }
}
DependencyGraph dependencyGraph(Session& session, const String& excludedClip = {}) {
    DependencyGraph graph;
    for (auto* track : te::getAudioTracks(*session.edit)) for (auto* clip : track->getClips()) {
        const auto player = clip->state.getChildWithName(playerType);
        if (player.isValid() && clip->itemID.toString() != excludedClip)
            addDependencies(graph, session, track->itemID.toString(), readPlayerSettings(player));
    }
    return graph;
}
std::vector<String> dependencyOrder(const DependencyGraph& graph) {
    std::set<String> visiting, visited;
    std::vector<String> result;
    const auto visit = [&](const auto& self, const String& id) -> void {
        if (visited.contains(id)) return;
        require(visiting.insert(id).second, "Player reference tracks cannot form a cycle");
        if (const auto node = graph.find(id); node != graph.end()) for (const auto& reference : node->second) self(self, reference);
        visiting.erase(id);
        visited.insert(id);
        result.push_back(id);
    };
    for (const auto& [id, references] : graph) visit(visit, id);
    return result;
}
}

void validatePlayerReferences(Session& session, const PlayerSettings& settings, const String& ownerId, const String& clipId) {
    const auto check = [&](const String& id) {
        if (id.isEmpty()) return;
        auto* target = session.track(id);
        require(!isMixerTrack(*target) && !isFrozenTrack(*target), "Choose an editable audio or MIDI reference track");
        require(id != ownerId, "A player cannot follow its own track");
    };
    check(settings.grooveTrackId);
    check(settings.kickTrackId);
    require(settings.grooveId.isEmpty() || settings.grooveTrackId.isEmpty(), "Choose a groove template or a reference track");
    if (settings.grooveId.isNotEmpty()) readGroove(*session.edit, settings.grooveId);
    auto graph = dependencyGraph(session, clipId);
    if (ownerId.isNotEmpty()) addDependencies(graph, session, ownerId, settings);
    dependencyOrder(graph);
}

std::vector<te::MidiClip*> orderedPlayerClips(Session& session) {
    std::vector<te::MidiClip*> clips;
    const auto order = dependencyOrder(dependencyGraph(session));
    for (const auto& id : order) for (auto* track : te::getAudioTracks(*session.edit)) if (track->itemID.toString() == id && !isFrozenTrack(*track))
        for (auto* item : track->getClips()) if (auto* clip = dynamic_cast<te::MidiClip*>(item); clip && clip->state.getChildWithName(playerType).isValid()) clips.push_back(clip);
    return clips;
}

PlayerInput playerInput(Session& session, const PlayerSettings& settings, double first, double last,
    std::map<String, std::pair<String, players::Groove>>& referenceGrooves) {
    auto& edit = *session.edit;
    const auto harmony = readHarmony(edit);
    const auto markers = songMarkers(edit);
    PlayerInput input;
    std::set<String> sources;
    for (auto at = first; at < last - timelineEpsilon;) {
        const auto meter = meterBarAt(edit.tempoSequence, at);
        players::Bar bar;
        bar.start = at;
        bar.end = std::min(last, meter.end);
        bar.gridOrigin = meter.start;
        for (int index = 0; index < markers.size(); ++index) {
            const auto& marker = markers[index];
            const double start = marker["startBeat"];
            const auto end = !marker["endBeat"].isVoid() ? (double)marker["endBeat"]
                : index + 1 < markers.size() ? (double)markers[index + 1]["startBeat"] : last;
            if (start >= bar.end - timelineEpsilon || end <= bar.start + timelineEpsilon) continue;
            const auto name = marker["name"].toString().toLowerCase();
            if (name.contains("chorus") || name.contains("副歌") || name.contains("refrain")) bar.energyLift = .14;
            if (end > bar.start + timelineEpsilon && end <= bar.end + timelineEpsilon) bar.sectionEnd = true;
        }
        if (markers.isEmpty() && bar.end >= last - timelineEpsilon) bar.sectionEnd = true;
        for (double beat = bar.start; beat < bar.end - timelineEpsilon;) {
            const HarmonyChord* selected = nullptr;
            double end = bar.end;
            for (const auto& chord : harmony.chords) {
                if (chord.start <= beat + timelineEpsilon && chord.end > beat + timelineEpsilon) { selected = &chord; end = std::min(end, chord.end); break; }
                if (chord.start > beat + timelineEpsilon) end = std::min(end, chord.start);
            }
            if (selected) { bar.chords.push_back(convertChord(*selected, beat, end)); sources.insert("chord_track"); }
            else if (const auto detected = detectedChord(edit, beat, end)) {
                bar.chords.push_back(convertChord(*detected, beat, end)); sources.insert("detected");
            } else { bar.chords.push_back(defaultChord(edit, beat, end)); sources.insert("project_key"); }
            beat = end;
        }
        if (settings.grooveId.isNotEmpty()) {
            bool exists = false;
            for (const auto& groove : grooveSummaries(edit)) exists |= groove["id"].toString() == settings.grooveId;
            if (exists) bar.groove = projectGroove(edit, settings.grooveId);
            else input.warning = String::fromUTF8("律动模板不可用，已使用演奏员网格");
        }
        else if (settings.grooveTrackId.isNotEmpty()) {
            te::AudioTrack* reference = nullptr;
            for (auto* track : te::getAudioTracks(edit)) if (track->itemID.toString() == settings.grooveTrackId) reference = track;
            if (reference && !isFrozenTrack(*reference)) {
                if (auto* source = referenceClip(*reference, bar.start)) bar.groove = capturedGroove(session, *source, referenceGrooves);
                else input.warning = String::fromUTF8("参考轨没有可提取的片段，已使用演奏员网格");
            } else input.warning = String::fromUTF8("参考轨道不可用，已使用演奏员网格");
        }
        bar.groove.amount = settings.grooveAmount;
        if (settings.engine.kind == players::Kind::bass && settings.engine.followKick) {
            const auto kickTrack = settings.kickTrackId.isNotEmpty() ? settings.kickTrackId : automaticKickTrack(session);
            for (auto* track : te::getAudioTracks(edit)) {
                if (track->itemID.toString() == kickTrack) { collectKicks(*track, bar); break; }
            }
        }
        input.bars.push_back(std::move(bar));
        require(input.bars.size() <= 1024, "Player clips support up to 1024 bars");
        at = input.bars.back().end;
    }
    for (const auto& source : sources) input.harmonySource += (input.harmonySource.isEmpty() ? "" : "+") + source;
    return input;
}
}
