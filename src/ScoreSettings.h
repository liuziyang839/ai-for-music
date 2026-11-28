#pragma once
#include "Commands.h"

namespace afm::scoreSettings {
inline constexpr auto property = "AFM_SCORE_SETTINGS";

inline var stored(const juce::ValueTree& state) {
    auto parsed = juce::JSON::parse(state[property].toString());
    return parsed.isObject() ? parsed : object({});
}

inline var snapshot(Session& session) {
    auto config = stored(session.edit->state);
    if (!config["layout"].isObject()) config.getDynamicObject()->setProperty("layout", object({}));
    if (!config["tracks"].isObject()) config.getDynamicObject()->setProperty("tracks", object({}));
    if (!config["order"].isArray()) config.getDynamicObject()->setProperty("order", juce::Array<var>{});
    return config;
}

inline void choice(const var& p, const juce::Identifier& field, std::initializer_list<const char*> choices) {
    const auto value = stringField(p, field);
    require(std::any_of(choices.begin(), choices.end(), [&](auto option) { return value == option; }),
            "Invalid score option: " + field.toString());
}

inline void text(const var& p, const juce::Identifier& field, int limit) {
    require(p[field].isString() && p[field].toString().length() <= limit, "Invalid score text: " + field.toString());
}

inline void layoutField(const var& p, const juce::Identifier& field) {
    if (field == juce::Identifier("title") || field == juce::Identifier("subtitle")
        || field == juce::Identifier("composer") || field == juce::Identifier("arranger")) text(p, field, 256);
    else if (field == juce::Identifier("paper")) choice(p, field, {"a4", "letter"});
    else if (field == juce::Identifier("orientation")) choice(p, field, {"portrait", "landscape"});
    else if (field == juce::Identifier("pitch")) choice(p, field, {"concert", "written"});
    else if (field == juce::Identifier("instrumentNames")) choice(p, field, {"en", "zh", "track"});
    else if (field == juce::Identifier("staffSizeMm")) numberField(p, field, 3, 10);
    else if (field == juce::Identifier("firstSystemIndentMm")) numberField(p, field, 0, 35);
    else if (field == juce::Identifier("barsPerSystem")) integerField(p, field, 1, 32);
    else if (field == juce::Identifier("barNumbers")) integerField(p, field, -1, 32);
    else if (field == juce::Identifier("showChords") || field == juce::Identifier("showRehearsal")
        || field == juce::Identifier("showTempo") || field == juce::Identifier("multiMeasureRests")) boolField(p, field);
    else if (field == juce::Identifier("marginsMm")) {
        const auto margins = p[field];
        require(margins.isObject() && margins.getDynamicObject()->getProperties().size() == 4, "Supply all four score margins");
        for (auto side : {"left", "right", "top", "bottom"}) numberField(margins, side, 5, 40);
    } else require(false, "Unknown score layout option: " + field.toString());
}

template<class Validate>
inline var merge(var destination, const var& patch, Validate validate) {
    require(patch.isObject(), "Score settings patch must be an object");
    if (!destination.isObject()) destination = object({});
    for (const auto& field : patch.getDynamicObject()->getProperties()) {
        if (field.value.isVoid()) destination.getDynamicObject()->removeProperty(field.name);
        else {
            validate(patch, field.name);
            destination.getDynamicObject()->setProperty(field.name, field.value);
        }
    }
    return destination;
}

inline var trackPatch(var current, const var& patch) {
    auto part = patch["partLayout"];
    if (part.isObject()) part = merge(current["partLayout"].clone(), part, layoutField);
    auto fields = patch.clone();
    if (fields.isObject() && part.isObject()) fields.getDynamicObject()->setProperty("partLayout", part);
    return merge(current, fields, [](const var& p, const juce::Identifier& field) {
        if (field == juce::Identifier("instrument")) choice(p, field, {"treble", "piano", "violin", "viola", "cello", "bass",
            "flute", "oboe", "bassoon", "clarinet-bb", "trumpet-bb", "horn-f", "alto-sax-eb", "tenor-sax-bb",
            "trombone", "guitar", "bass-guitar", "drums", "voice"});
        else if (field == juce::Identifier("included") || field == juce::Identifier("connectBarlines")) boolField(p, field);
        else if (field == juce::Identifier("group")) text(p, field, 80);
        else if (field == juce::Identifier("name")) text(p, field, 128);
        else if (field == juce::Identifier("abbreviation")) text(p, field, 64);
        else if (field == juce::Identifier("groupSymbol")) choice(p, field, {"none", "bracket", "brace"});
        else if (field == juce::Identifier("grid")) choice(p, field, {"auto", "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T"});
        else if (field == juce::Identifier("splitPitch")) integerField(p, field, 0, 127);
        else if (field == juce::Identifier("voiceThresholdBeats")) numberField(p, field, 0, 1);
        else if (field == juce::Identifier("partLayout")) require(p[field].isObject(), "Invalid part layout");
        else if (field == juce::Identifier("drumMap")) {
            const auto map = p[field];
            require(map.isObject() && map.getDynamicObject()->getProperties().size() <= 128, "Invalid drum map");
            for (const auto& entry : map.getDynamicObject()->getProperties()) {
                const auto key = entry.name.toString();
                const auto pitch = key.getIntValue();
                require(pitch >= 0 && pitch <= 127 && key == String(pitch) && entry.value.isObject()
                    && entry.value.getDynamicObject()->getProperties().size() == 2, "Invalid drum pitch entry");
                integerField(entry.value, "position", -6, 14);
                choice(entry.value, "head", {"normal", "x", "diamond", "triangle"});
            }
        } else require(false, "Unknown score track option: " + field.toString());
    });
}

inline var command(Session& session, const String& method, const var& p) {
    auto config = snapshot(session);
    if (method == "score.get") return config;
    auto& properties = *config.getDynamicObject();
    if (method == "score.set_layout") {
        properties.setProperty("layout", merge(config["layout"], p["patch"], layoutField));
    } else if (method == "score.set_track") {
        const auto id = stringField(p, "trackId");
        session.track(id);
        const auto tracks = config["tracks"];
        const juce::Identifier key(id);
        if (p.hasProperty("patch") && p["patch"].isVoid()) tracks.getDynamicObject()->removeProperty(key);
        else tracks.getDynamicObject()->setProperty(key, trackPatch(tracks[key], p["patch"]));
    } else if (method == "score.reorder") {
        const auto* ids = p["trackIds"].getArray();
        require(ids && ids->size() <= 1024, "Invalid score track order");
        juce::StringArray seen;
        for (const auto& id : *ids) {
            require(id.isString() && !seen.contains(id.toString()), "Invalid or duplicate score track ID");
            session.track(id.toString());
            seen.add(id.toString());
        }
        properties.setProperty("order", *ids);
    } else require(false, "Unknown command: " + method);
    session.edit->state.setProperty(property, juce::JSON::toString(config, true), &session.edit->getUndoManager());
    return config;
}
}
