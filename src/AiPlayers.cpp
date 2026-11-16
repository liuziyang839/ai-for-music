#include "AiPlayers.h"
#include "AiPlayerContext.h"
#include "Commands.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Harmony.h"
#include "Timeline.h"
#include <chrono>

namespace afm {
using namespace juce;
namespace {
constexpr const char* pieceNames[] = {"kick", "snare", "closedHat", "openHat", "toms", "crash", "percussion", "clap"};
const char* kindName(players::Kind kind) {
    if (kind == players::Kind::bass) return "bass";
    return kind == players::Kind::keyboard ? "keyboard" : "drummer";
}
const char* textureName(players::Texture texture) {
    if (texture == players::Texture::arpeggio) return "arpeggio";
    return texture == players::Texture::syncopated ? "syncopated" : "block";
}
String displayName(players::Kind kind) {
    if (kind == players::Kind::bass) return String::fromUTF8("AI 贝斯");
    return String::fromUTF8(kind == players::Kind::keyboard ? "AI 键盘" : "AI 鼓手");
}
void validateFields(const var& params, const StringArray& additional, bool allowSettings = true) {
    require(params.isObject(), "Player parameters must be an object");
    const StringArray settings{"kind", "style", "complexity", "energy", "fill", "swing", "humanize", "seed", "pieces",
        "low", "high", "followKick", "texture", "grooveTrackId", "grooveId", "grooveAmount", "kickTrackId"};
    for (const auto& field : params.getDynamicObject()->getProperties())
        require((allowSettings && settings.contains(field.name.toString())) || additional.contains(field.name.toString()), "Unknown player field: " + field.name.toString());
}
PlayerSettings parseSettings(const var& params, PlayerSettings settings = {}, bool creating = false) {
    auto& p = settings.engine;
    if (params.hasProperty("kind")) {
        const auto name = stringField(params, "kind");
        require(name == "drummer" || name == "bass" || name == "keyboard", "Choose drummer, bass or keyboard");
        const auto kind = name == "bass" ? players::Kind::bass : name == "keyboard" ? players::Kind::keyboard : players::Kind::drummer;
        require(creating || kind == p.kind, "Create another player to change its kind");
        p.kind = kind;
        if (creating && kind == players::Kind::keyboard) { p.low = 48; p.high = 84; }
        if (creating && kind == players::Kind::bass) { p.low = 28; p.high = 52; }
    }
    if (params.hasProperty("style")) {
        p.style = stringField(params, "style").toStdString();
        if (creating && !params.hasProperty("swing")) p.swing = players::style(p.style).suggestedSwing;
    }
    if (params.hasProperty("complexity")) p.complexity = numberField(params, "complexity", 0, 1);
    if (params.hasProperty("energy")) p.energy = numberField(params, "energy", 0, 1);
    if (params.hasProperty("fill")) p.fill = numberField(params, "fill", 0, 1);
    if (params.hasProperty("swing")) p.swing = numberField(params, "swing", .5, .75);
    if (params.hasProperty("humanize")) p.humanize = numberField(params, "humanize", 0, 1);
    if (params.hasProperty("seed")) {
        const auto value = numberField(params, "seed", 0, 4294967295.);
        require(value == std::floor(value), "Player seed must be an integer");
        p.seed = (uint32_t)value;
    }
    if (params.hasProperty("low")) p.low = integerField(params, "low", 0, 127);
    if (params.hasProperty("high")) p.high = integerField(params, "high", 0, 127);
    if (params.hasProperty("followKick")) p.followKick = boolField(params, "followKick");
    if (params.hasProperty("texture")) {
        const auto texture = stringField(params, "texture");
        require(texture == "block" || texture == "arpeggio" || texture == "syncopated", "Choose block, arpeggio or syncopated texture");
        p.texture = texture == "arpeggio" ? players::Texture::arpeggio : texture == "syncopated" ? players::Texture::syncopated : players::Texture::block;
    }
    if (params.hasProperty("pieces")) {
        require(params["pieces"].isObject(), "Player drum pieces must be an object");
        for (const auto& entry : params["pieces"].getDynamicObject()->getProperties()) {
            int index = 0;
            while (index < players::pieceCount && entry.name.toString() != pieceNames[index]) ++index;
            require(index < players::pieceCount, "Unknown player drum piece");
            p.pieces[(size_t)index] = boolField(params["pieces"], entry.name);
        }
    }
    for (const auto* field : {"grooveTrackId", "grooveId", "kickTrackId"}) if (params.hasProperty(field))
        require(params[field].isString() && params[field].toString().length() <= 128, "Player reference IDs must be strings");
    if (params.hasProperty("grooveTrackId")) settings.grooveTrackId = params["grooveTrackId"].toString();
    if (params.hasProperty("grooveId")) settings.grooveId = params["grooveId"].toString();
    if (params.hasProperty("kickTrackId")) settings.kickTrackId = params["kickTrackId"].toString();
    if (params.hasProperty("grooveAmount")) settings.grooveAmount = numberField(params, "grooveAmount", 0, 1);
    players::validate(p);
    return settings;
}
void writeSettings(ValueTree state, const PlayerSettings& settings, UndoManager* undo) {
    const auto value = playerSettingsSnapshot(settings);
    for (const auto& property : value.getDynamicObject()->getProperties()) {
        const auto stored = property.name == Identifier("pieces") ? var(JSON::toString(property.value, true)) : property.value;
        state.setProperty(property.name, stored, undo);
    }
    state.setProperty("version", 1, undo);
}

String voicingString(const std::vector<int>& pitches) {
    Array<var> values;
    for (const auto pitch : pitches) values.add(pitch);
    return JSON::toString(values, true);
}
std::vector<int> readVoicing(const String& value) {
    std::vector<int> pitches;
    const auto parsed = JSON::parse(value);
    if (const auto* items = parsed.getArray()) for (const auto& item : *items) pitches.push_back((int)item);
    return pitches;
}
String inputKey(const PlayerSettings& settings, const players::Bar& bar, double origin, const std::vector<int>& previous) {
    Array<var> chords, cells, kicks;
    if (settings.engine.kind != players::Kind::drummer) for (const auto& chord : bar.chords) {
        Array<var> tones;
        for (const auto pitch : chord.pitchClasses) tones.add(pitch);
        chords.add(object({{"first", chord.start}, {"last", chord.end}, {"root", chord.root}, {"bass", chord.bass}, {"tones", tones}}));
    }
    if (!bar.groove.cells.empty()) {
        const auto first = (long long)std::floor((bar.start - bar.groove.origin) / bar.groove.grid);
        const auto last = (long long)std::ceil((bar.end - bar.groove.origin) / bar.groove.grid);
        const auto count = (long long)bar.groove.cells.size();
        for (auto index = first; index <= last; ++index) {
            const auto& cell = bar.groove.cells[(size_t)((index % count + count) % count)];
            cells.add(object({{"index", (int64)index}, {"offset", cell.offset}, {"velocity", cell.velocityDelta}, {"present", cell.present}}));
        }
    }
    for (const auto at : bar.kicks) kicks.add(at);
    const auto value = object({{"engineVersion", 1}, {"settings", playerSettingsSnapshot(settings)}, {"start", bar.start}, {"end", bar.end}, {"origin", origin}, {"gridOrigin", bar.gridOrigin},
        {"energyLift", bar.energyLift}, {"sectionEnd", bar.sectionEnd}, {"chords", chords}, {"kicks", kicks},
        {"grid", bar.groove.grid}, {"phase", bar.groove.origin}, {"amount", bar.groove.amount}, {"cells", cells},
        {"voices", voicingString(previous)}});
    return String::toHexString(JSON::toString(value, true).hashCode64());
}

struct CachedBar { String key; std::vector<int> voicing; int noteCount = 0; };
struct BarUpdate { players::Bar bar; players::Result result; String key; };
struct Plan { std::vector<BarUpdate> updates; double milliseconds = 0; };
Plan planPlayer(PlayerSettings settings, PlayerInput input, std::map<double, CachedBar> previous, double origin, bool force) {
    require(!MessageManager::getInstance()->isThisTheMessageThread(), "Player generation requires a worker thread");
    const auto started = std::chrono::steady_clock::now();
    Plan plan;
    std::vector<int> voices;
    int noteCount = 0;
    for (const auto& bar : input.bars) {
        const auto key = inputKey(settings, bar, origin, voices);
        const auto found = previous.find(bar.start);
        if (!force && found != previous.end() && found->second.key == key) {
            voices = found->second.voicing;
            noteCount += found->second.noteCount;
        } else {
            auto generated = players::generateBar(settings.engine, bar, voices);
            noteCount += (int)generated.notes.size();
            voices = generated.lastVoicing;
            plan.updates.push_back({bar, std::move(generated), key});
        }
        require(noteCount <= 10000, "Player clip exceeds 10000 notes");
    }
    plan.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return plan;
}

void installPlan(te::MidiClip& clip, const PlayerInput& input, const Plan& plan, UndoManager* undo, bool force) {
    auto& sequence = clip.getSequence();
    auto link = clip.state.getChildWithName(playerType);
    std::set<double> retained, changed;
    for (const auto& bar : input.bars) retained.insert(bar.start);
    for (const auto& update : plan.updates) changed.insert(update.bar.start);
    const auto oldNotes = sequence.getNotes();
    for (auto* note : oldNotes) {
        const auto start = (double)note->state[playerNoteBar];
        if (force || !note->state.hasProperty(playerNoteBar) || !retained.contains(start) || changed.contains(start)) sequence.removeNote(*note, undo);
    }
    for (int index = link.getNumChildren(); --index >= 0;) {
        const auto child = link.getChild(index);
        const auto start = (double)child["startBeat"];
        if (child.hasType(playerBarType) && (force || !retained.contains(start) || changed.contains(start))) link.removeChild(index, undo);
    }
    const auto origin = clip.getStartBeat().inBeats();
    for (const auto& update : plan.updates) {
        for (const auto& note : update.result.notes) {
            auto* created = sequence.addNote(note.pitch, te::BeatPosition::fromBeats(note.start - origin),
                te::BeatDuration::fromBeats(note.length), note.velocity, 0, undo);
            created->state.setProperty(playerNoteBar, update.bar.start, undo);
        }
        auto state = te::createValueTree(playerBarType, "startBeat", update.bar.start, "endBeat", update.bar.end,
            "input", update.key, "voicing", voicingString(update.result.lastVoicing), "noteCount", (int)update.result.notes.size());
        link.appendChild(state, undo);
    }
    link.setProperty("originBeat", origin, undo);
    link.setProperty("lengthBeats", clipLength(clip), undo);
    if (clip.getPosition().offset != te::TimeDuration()) clip.setOffset({});
}

te::MidiClip& editablePlayer(Session& session, const String& id) {
    auto* clip = session.midiClip(id);
    require(clip->state.getChildWithName(playerType).isValid(), "演奏员片段不存在，请选择演奏员片段");
    auto* owner = dynamic_cast<te::AudioTrack*>(clip->getTrack());
    require(owner && !isMixerTrack(*owner), "Player requires an instrument track");
    requireEditableClips(*owner);
    require(!session.edit->getTransport().isRecording(), "Stop recording before editing a player");
    return *clip;
}

void initialiseSynth(te::AudioTrack& track, players::Kind kind) {
    for (auto* synth : userPlugins(track.pluginList)) {
        if (!dynamic_cast<te::FourOscPlugin*>(synth)) continue;
        const auto set = [&](const String& id, float value) {
            for (auto parameter : synth->getAutomatableParameters()) if (parameter->paramID == id) parameter->setParameter(value, sendNotification);
        };
        set("ampAttack", .004f);
        set("ampDecay", kind == players::Kind::keyboard ? 1.2f : .24f);
        set("ampSustain", kind == players::Kind::keyboard ? 12.f : 75.f);
        set("ampRelease", kind == players::Kind::keyboard ? .22f : .07f);
        if (kind == players::Kind::keyboard) { set("tune2", 12.f); set("level2", -18.f); }
    }
}
}

PlayerSettings readPlayerSettings(ValueTree state) {
    auto value = object({});
    const StringArray numbers{"complexity", "energy", "fill", "swing", "humanize", "grooveAmount"};
    const StringArray integers{"seed", "low", "high"};
    for (int index = 0; index < state.getNumProperties(); ++index) {
        const auto key = state.getPropertyName(index);
        const auto name = key.toString();
        if (name == "version" || name == "originBeat" || name == "lengthBeats") continue;
        const auto& raw = state[key];
        if (name == "pieces")
            value.getDynamicObject()->setProperty(key, JSON::parse(raw.toString()));
        else if (numbers.contains(name))
            value.getDynamicObject()->setProperty(key, raw.isString() ? var(raw.toString().getDoubleValue()) : raw);
        else if (integers.contains(name))
            value.getDynamicObject()->setProperty(key, raw.isString() ? var(raw.toString().getLargeIntValue()) : raw);
        else if (name == "followKick") {
            const bool flag = raw.isBool() ? (bool)raw : raw.isString()
                ? (raw.toString().trim() == "1" || raw.toString().trim().equalsIgnoreCase("true")) : (bool)raw;
            value.getDynamicObject()->setProperty(key, flag);
        } else
            value.getDynamicObject()->setProperty(key, raw);
    }
    return parseSettings(value, {}, true);
}
var playerSettingsSnapshot(const PlayerSettings& settings) {
    const auto& p = settings.engine;
    auto pieces = object({});
    for (int index = 0; index < players::pieceCount; ++index) pieces.getDynamicObject()->setProperty(pieceNames[index], p.pieces[(size_t)index]);
    return object({{"kind", kindName(p.kind)}, {"style", String(p.style)}, {"complexity", p.complexity}, {"energy", p.energy},
        {"fill", p.fill}, {"swing", p.swing}, {"humanize", p.humanize}, {"seed", (int64)p.seed}, {"pieces", pieces},
        {"low", p.low}, {"high", p.high}, {"followKick", p.followKick}, {"texture", textureName(p.texture)},
        {"grooveTrackId", settings.grooveTrackId}, {"grooveId", settings.grooveId}, {"grooveAmount", settings.grooveAmount}, {"kickTrackId", settings.kickTrackId}});
}
var playerSnapshot(const te::Clip& clip) {
    const auto state = clip.state.getChildWithName(playerType);
    return state.isValid() ? playerSettingsSnapshot(readPlayerSettings(state)) : var();
}

AiPlayers::AiPlayers(Session& owner) : session(owner) {
    for (auto* track : te::getAudioTracks(*session.edit)) {
        for (auto* clip : track->getClips()) hasPlayers |= clip->state.getChildWithName(playerType).isValid();
        for (const auto& child : frozenSource(*track)) hasPlayers |= child.getChildWithName(playerType).isValid();
    }
}
AiPlayers::~AiPlayers() = default;

AiPlayers::SavedPlayers AiPlayers::capture() const {
    SavedPlayers result;
    for (auto* track : te::getAudioTracks(*session.edit)) for (auto* item : track->getClips())
        if (auto* clip = dynamic_cast<te::MidiClip*>(item); clip && clip->state.getChildWithName(playerType).isValid())
            result[clip->itemID.toString()] = {clip->state.getChildWithName(playerType).createCopy(), clip->getSequence().state.createCopy()};
    return result;
}
void AiPlayers::restore(const SavedPlayers& saved) {
    for (const auto& [id, value] : saved) {
        auto* clip = session.midiClip(id);
        clip->state.getChildWithName(playerType).copyPropertiesAndChildrenFrom(value.settings, nullptr);
        clip->getSequence().state.copyPropertiesAndChildrenFrom(value.sequence, nullptr);
    }
}
bool AiPlayers::finishGesture(bool cancel) {
    if (!gesture) return false;
    const auto completed = std::move(*gesture);
    gesture.reset();
    const auto after = capture();
    restore(completed.before);
    completedGestures.insert(completed.id);
    if (completedGestures.size() > 256) completedGestures.erase(completedGestures.begin());
    if (cancel) return false;
    auto beforeChanged = completed.before, afterChanged = after;
    for (auto it = beforeChanged.begin(); it != beforeChanged.end();) {
        const auto found = afterChanged.find(it->first);
        if (found != afterChanged.end() && it->second.settings.isEquivalentTo(found->second.settings)
            && it->second.sequence.isEquivalentTo(found->second.sequence)) {
            afterChanged.erase(found);
            it = beforeChanged.erase(it);
        } else ++it;
    }
    if (beforeChanged.empty()) return false;
    auto* sessionPointer = &session;
    const auto projectState = session.edit->state;
    const auto apply = [sessionPointer, projectState](const SavedPlayers& states) {
        require(sessionPointer->edit && sessionPointer->edit->state == projectState, "Player gesture belongs to another project");
        for (const auto& [id, value] : states) {
            auto* clip = sessionPointer->midiClip(id);
            clip->state.getChildWithName(playerType).copyPropertiesAndChildrenFrom(value.settings, nullptr);
            clip->getSequence().state.copyPropertiesAndChildrenFrom(value.sequence, nullptr);
        }
    };
    auto& undo = session.edit->getUndoManager();
    undo.beginNewTransaction("players.set");
    undo.perform(new CallbackAction([apply, afterChanged] { apply(afterChanged); }, [apply, beforeChanged] { apply(beforeChanged); }));
    undo.beginNewTransaction();
    return true;
}

var AiPlayers::summary(te::MidiClip& clip) const {
    auto result = playerSnapshot(clip);
    auto* value = result.getDynamicObject();
    value->setProperty("clipId", clip.itemID.toString());
    value->setProperty("trackId", clip.getTrack()->itemID.toString());
    value->setProperty("startBeat", clip.getStartBeat().inBeats());
    value->setProperty("lengthBeats", clipLength(clip));
    value->setProperty("noteCount", visibleNotes(clip).size());
    value->setProperty("workerThread", true);
    if (const auto found = statistics.find(clip.itemID.toString()); found != statistics.end()) {
        value->setProperty("updatedBars", found->second.updatedBars);
        value->setProperty("generationMs", found->second.generationMs);
        value->setProperty("publicationMs", found->second.publicationMs);
        value->setProperty("harmonySource", found->second.harmonySource);
        value->setProperty("warning", found->second.warning);
    }
    return result;
}
var AiPlayers::list() const {
    Array<var> entries, catalog;
    for (auto* track : te::getAudioTracks(*session.edit)) {
        for (auto* item : track->getClips()) if (auto* clip = dynamic_cast<te::MidiClip*>(item); clip && clip->state.getChildWithName(playerType).isValid())
            entries.add(summary(*clip));
        for (const auto& child : frozenSource(*track)) if (child.getChildWithName(playerType).isValid()) {
            auto entry = playerSettingsSnapshot(readPlayerSettings(child.getChildWithName(playerType)));
            entry.getDynamicObject()->setProperty("clipId", te::EditItemID::fromID(child).toString());
            entry.getDynamicObject()->setProperty("trackId", track->itemID.toString());
            entry.getDynamicObject()->setProperty("frozen", true);
            entries.add(entry);
        }
    }
    for (const auto& style : players::styles()) catalog.add(object({{"id", style.id}, {"name", String::fromUTF8(style.name)},
        {"suggestedSwing", style.suggestedSwing}, {"backbeatMinimum", style.backbeatMinimum}}));
    return object({{"players", entries}, {"styles", catalog}});
}

void AiPlayers::refresh(UndoManager* undo) {
    if (!hasPlayers) return;
    const auto clips = orderedPlayerClips(session);
    for (auto* clip : clips) {
        const auto link = clip->state.getChildWithName(playerType);
        const auto settings = readPlayerSettings(link);
        const auto first = clip->getStartBeat().inBeats(), last = clip->getEndBeat().inBeats();
        require(last - first <= 4096 && last > first, "Player clips support at most 4096 beats");
        const auto input = playerInput(session, settings, first, last, referenceGrooves);
        const auto force = !link.hasProperty("originBeat") || std::abs((double)link["originBeat"] - first) > timelineEpsilon
            || std::abs((double)link["lengthBeats"] - (last - first)) > timelineEpsilon || clip->getPosition().offset != te::TimeDuration();
        std::map<double, CachedBar> cache;
        for (const auto& bar : link) if (bar.hasType(playerBarType))
            cache[(double)bar["startBeat"]] = {bar["input"].toString(), readVoicing(bar["voicing"].toString()), (int)bar["noteCount"]};
        auto worker = std::async(std::launch::async, [=] { return planPlayer(settings, input, cache, first, force); });
        const auto plan = worker.get();
        auto& stats = statistics[clip->itemID.toString()];
        stats.harmonySource = input.harmonySource;
        stats.warning = input.warning;
        if (plan.updates.empty() && !force) continue;
        stats.updatedBars.clear();
        for (const auto& update : plan.updates) stats.updatedBars.add(update.bar.start);
        stats.generationMs = plan.milliseconds;
        const auto publication = Time::getMillisecondCounterHiRes();
        installPlan(*clip, input, plan, undo, force);
        stats.publicationMs = Time::getMillisecondCounterHiRes() - publication;
    }
}

var AiPlayers::setLive(const var& p) {
    const auto phase = stringField(p, "phase"), id = stringField(p, "gestureId");
    require(phase == "begin" || phase == "update" || phase == "end" || phase == "cancel", "Unknown player gesture phase");
    require(id.length() <= 128, "Player gesture ID is too long");
    const auto clipId = stringField(p, "clipId");
    auto& clip = editablePlayer(session, clipId);
    if (!gesture && completedGestures.contains(id) && (phase == "end" || phase == "cancel")) return summary(clip);
    if (phase == "begin") {
        require(!gesture, "Another player gesture is active");
        gesture = Gesture{id, clipId, capture()};
        return summary(clip);
    }
    require(gesture && gesture->id == id && gesture->clipId == clipId, "Player gesture is stale");
    if (phase == "cancel") { finishGesture(true); return summary(clip); }
    const auto link = clip.state.getChildWithName(playerType);
    const auto settings = parseSettings(p, readPlayerSettings(link));
    validatePlayerReferences(session, settings, clip.getTrack()->itemID.toString(), clip.itemID.toString());
    const auto before = capture();
    try {
        writeSettings(link, settings, nullptr);
        refresh(nullptr);
    } catch (...) { restore(before); throw; }
    if (phase == "end") finishGesture();
    return summary(clip);
}

var AiPlayers::command(const String& method, const var& p) {
    if (method == "players.list") {
        require(p.isVoid() || (p.isObject() && p.getDynamicObject()->getProperties().isEmpty()), "players.list takes no parameters");
        return list();
    }
    require(method == "players.create" || method == "players.set" || method == "players.regenerate"
        || method == "players.convert" || method == "players.generate", "Unknown player command");
    require(!session.edit->getTransport().isRecording(), "Stop recording before editing players");
    if (method == "players.convert" || method == "players.regenerate") validateFields(p, {"clipId"}, false);
    else if (method == "players.create") validateFields(p, {"trackId", "startBeat", "lengthBeats", "name"});
    else if (method == "players.generate") validateFields(p, {"clipId"});
    else validateFields(p, {"clipId", "phase", "gestureId"});
    if (method == "players.set" && p.hasProperty("phase")) return setLive(p);
    auto* undo = &session.edit->getUndoManager();
    if (method == "players.create" || method == "players.generate") {
        stringField(p, "kind");
        const auto settings = parseSettings(p, {}, true);
        validatePlayerReferences(session, settings, p["trackId"].toString());
        te::MidiClip* clip = nullptr;
        if (method == "players.generate") {
            clip = session.midiClip(stringField(p, "clipId"));
            auto* owner = dynamic_cast<te::AudioTrack*>(clip->getTrack());
            require(owner && isInstrumentTrack(*owner), "Choose an instrument MIDI clip");
            requireEditableClips(*owner);
            require(!clip->state.getChildWithName(playerType).isValid() && !clip->state.getChildWithName(harmonyPartType).isValid()
                && !clip->state.hasProperty(drumPatternProperty) && !clip->state.hasProperty(patternProperty) && !clip->isLooping(), "Choose an ordinary non-looped MIDI clip");
        } else {
            const auto start = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0, 1000000) : 0.;
            const auto length = p.hasProperty("lengthBeats") ? numberField(p, "lengthBeats", .0625, 4096) : 32.;
            require(beatTime(*session.edit, start + length) <= te::Edit::getMaximumEditEnd(), "Player range exceeds the project time limit");
            te::AudioTrack* target = nullptr;
            if (p.hasProperty("trackId")) {
                target = session.track(stringField(p, "trackId"));
                require(!isMixerTrack(*target) && isInstrumentTrack(*target), "Choose an instrument track");
                requireEditableClips(*target);
                for (auto* existing : target->getClips()) require(existing->getEndBeat().inBeats() <= start + timelineEpsilon
                    || existing->getStartBeat().inBeats() >= start + length - timelineEpsilon, "Player clip would overlap an existing clip");
            } else {
                const auto created = session.execute("track.add", object({{"kind", "instrument"}, {"name", displayName(settings.engine.kind)},
                    {"instrument", settings.engine.kind != players::Kind::drummer}}));
                target = session.track(created["trackId"].toString());
                if (settings.engine.kind == players::Kind::drummer) {
                    session.execute("plugin.builtin", object({{"trackId", created["trackId"]}, {"type", "afm_drum_machine"}}));
                    session.execute("drum.kit_load", object({{"trackId", created["trackId"]}, {"kit", settings.engine.style == "electronic" ? 909 : 808}}));
                } else initialiseSynth(*target, settings.engine.kind);
            }
            const auto name = p.hasProperty("name") ? stringField(p, "name").substring(0, 128) : displayName(settings.engine.kind);
            clip = target->insertMIDIClip(name, {beatTime(*session.edit, start), beatTime(*session.edit, start + length)}, nullptr).get();
            require(clip, "Could not create player clip");
            clip->setMidiChannel(te::MidiChannel(settings.engine.kind == players::Kind::drummer ? 10 : 1));
        }
        auto link = clip->state.getOrCreateChildWithName(playerType, undo);
        validatePlayerReferences(session, settings, clip->getTrack()->itemID.toString(), clip->itemID.toString());
        writeSettings(link, settings, undo);
        hasPlayers = true;
        refresh(undo);
        auto result = summary(*clip);
        if (method == "players.generate") clip->state.removeChild(link, undo);
        return result;
    }
    auto& clip = editablePlayer(session, stringField(p, "clipId"));
    const auto link = clip.state.getChildWithName(playerType);
    if (method == "players.convert") {
        const auto result = summary(clip);
        clip.state.removeChild(link, undo);
        return result;
    }
    auto settings = parseSettings(p, readPlayerSettings(link));
    if (method == "players.regenerate") ++settings.engine.seed;
    validatePlayerReferences(session, settings, clip.getTrack()->itemID.toString(), clip.itemID.toString());
    writeSettings(link, settings, undo);
    refresh(undo);
    return summary(clip);
}
}
