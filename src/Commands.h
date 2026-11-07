#pragma once
#include "Session.h"
#include <cmath>

namespace afm {
inline String stringField(const var& p, const juce::Identifier& key) {
    require(p[key].isString() && p[key].toString().isNotEmpty(), "Missing string: " + key.toString());
    return p[key].toString();
}
inline double numberField(const var& p, const juce::Identifier& key, double low, double high) {
    const auto& v = p[key];
    require(v.isInt() || v.isInt64() || v.isDouble(), "Missing number: " + key.toString());
    const double n = v;
    require(std::isfinite(n) && n >= low && n <= high, "Out of range: " + key.toString());
    return n;
}
inline int integerField(const var& p, const juce::Identifier& key, int low, int high) {
    auto n = numberField(p, key, low, high);
    require(n == std::floor(n), key.toString() + " must be an integer");
    return (int)n;
}
inline bool boolField(const var& p, const juce::Identifier& key) {
    require(p[key].isBool(), key.toString() + " must be boolean");
    return (bool)p[key];
}
inline juce::Colour colourField(const var& p) {
    auto s = stringField(p, "color");
    require(s.length() == 7 && s[0] == '#' && s.substring(1).containsOnly("0123456789abcdefABCDEF"), "color must be #rrggbb");
    return juce::Colour::fromString("ff" + s.substring(1));
}
inline bool isUserPlugin(te::Plugin* p) {
    return !dynamic_cast<te::VolumeAndPanPlugin*>(p) && !dynamic_cast<te::LevelMeterPlugin*>(p);
}
inline bool isPluginReady(te::Plugin& plugin) {
    if (plugin.isInitialising()) return false;
    if (auto* external = dynamic_cast<te::ExternalPlugin*>(&plugin))
        return external->getAudioPluginInstance() && !external->isInitialisingAsync();
    return true;
}
var builtinStateProperties(te::Plugin&);
inline void seedParameterState(te::Plugin& plugin) {
    // Materialise attached defaults while creating/loading an object, so an
    // undo to a default does not need to invent a missing property afterwards.
    for (auto* ap : plugin.getAutomatableParameters()) ap->setParameter(ap->getCurrentExplicitValue(), juce::sendNotification);
    auto properties = builtinStateProperties(plugin);
    for (const auto& property : properties.getDynamicObject()->getProperties())
        plugin.state.setProperty(property.name, property.value, plugin.getUndoManager());
    if (auto* volume = dynamic_cast<te::VolumeAndPanPlugin*>(&plugin)) {
        if (!plugin.state.hasProperty("AFM_STATIC_VOLUME"))
            plugin.state.setProperty("AFM_STATIC_VOLUME", volume->volParam->getCurrentExplicitValue(), plugin.getUndoManager());
        if (!plugin.state.hasProperty("AFM_STATIC_PAN"))
            plugin.state.setProperty("AFM_STATIC_PAN", volume->panParam->getCurrentExplicitValue(), plugin.getUndoManager());
    }
}
class CallbackAction final : public juce::UndoableAction {
public:
    CallbackAction(std::function<void()> apply, std::function<void()> revert) : forward(std::move(apply)), backward(std::move(revert)) {}
    bool perform() override { forward(); return true; }
    bool undo() override { backward(); return true; }
private:
    std::function<void()> forward, backward;
};
inline juce::Array<te::Plugin*> userPlugins(const te::PluginList& list) {
    juce::Array<te::Plugin*> result;
    for (auto* p : list) if (isUserPlugin(p)) result.add(p);
    return result;
}
// Index in the visible user chain, translated before the fixed volume/meter tail.
inline int pluginInsertIndex(const te::PluginList& list, int index) {
    auto users = userPlugins(list);
    if (index < users.size()) return list.indexOf(users[index]);
    for (auto* p : list) if (!isUserPlugin(p)) return list.indexOf(p);
    return list.size();
}
inline te::TimePosition beatTime(const te::Edit& edit, double beat) {
    return edit.tempoSequence.toTime(te::BeatPosition::fromBeats(beat));
}
inline double timeBeat(const te::Edit& edit, te::TimePosition time) {
    return edit.tempoSequence.toBeats(time).inBeats();
}
inline double clipLength(const te::Clip& clip) {
    return timeBeat(clip.edit, clip.getPosition().getEnd()) - timeBeat(clip.edit, clip.getPosition().getStart());
}
juce::Array<var> visibleNotes(te::MidiClip&);
void settleClipOrder(te::Edit&);
bool isInstrumentTrack(te::AudioTrack&);
struct AutomationTarget {
    String param, name;
    te::AutomatableParameter* parameter;
};
std::vector<AutomationTarget> automationTargets(te::AudioTrack&);
juce::Array<var> automationSnapshot(te::AudioTrack&);
inline float staticGain(te::VolumeAndPanPlugin* volume) {
    return volume ? te::volumeFaderPositionToDB((float)volume->state.getProperty("AFM_STATIC_VOLUME", volume->volParam->getCurrentExplicitValue())) : 0.0f;
}
inline float staticPan(te::VolumeAndPanPlugin* volume) {
    return volume ? (float)volume->state.getProperty("AFM_STATIC_PAN", volume->panParam->getCurrentExplicitValue()) : 0.0f;
}
}
