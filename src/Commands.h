#pragma once
#include "Session.h"
#include "CueMix.h"
#include "RackZones.h"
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
inline constexpr auto freezeGroupProperty = "AFM_FREEZE_GROUP";
inline constexpr auto instrumentBusProperty = "AFM_INSTRUMENT_BUS";
inline bool isInstrumentOutputSlot(const te::Plugin& p) {
    return dynamic_cast<const te::RackInstance*>(&p) && p.state.hasProperty(instrumentBusProperty);
}
inline bool isUserPlugin(te::Plugin* p) {
    return p && !dynamic_cast<te::VolumeAndPanPlugin*>(p) && !dynamic_cast<te::LevelMeterPlugin*>(p)
        && !dynamic_cast<te::AuxSendPlugin*>(p) && !dynamic_cast<te::AuxReturnPlugin*>(p) && !isInstrumentOutputSlot(*p)
        && p->state[te::IDs::type].toString() != rackMidiZoneType
        && p->state[te::IDs::type].toString() != "afm_vca_envelope"
        && p->state[te::IDs::type].toString() != "afm_arpeggiator"
        && p->state[te::IDs::type].toString() != "afm_chord_pads"
        && p->state[te::IDs::type].toString() != "afm_vca_gain"
        && p->state[te::IDs::type].toString() != "afm_input_monitor"
        && p->state[te::IDs::type].toString() != cueSendPluginType;
}
inline bool isGroupTrack(const te::AudioTrack& track) { return track.state["AFM_KIND"].toString() == "group"; }
inline bool isVcaTrack(const te::AudioTrack& track) { return track.state["AFM_KIND"].toString() == "vca"; }
inline bool isFolderTrack(const te::AudioTrack& track) { return track.state["AFM_KIND"].toString() == "folder"; }
inline bool isSummingFolder(const te::AudioTrack& track) { return isFolderTrack(track) && track.state["AFM_FOLDER_TYPE"].toString() == "summing"; }
inline bool isReturnTrack(const te::AudioTrack& track) { return track.state["AFM_KIND"].toString() == "return"; }
inline bool isInstrumentOutputTrack(const te::AudioTrack& track) { return track.state["AFM_KIND"].toString() == "instrument_output"; }
inline bool isMixerTrack(const te::AudioTrack& track) { return isGroupTrack(track) || isReturnTrack(track) || isInstrumentOutputTrack(track) || isFolderTrack(track) || isVcaTrack(track); }
inline juce::ValueTree frozenSource(const te::AudioTrack& track) { return track.state.getChildWithName("AFM_FROZEN_SOURCE"); }
inline bool isFrozenTrack(const te::AudioTrack& track) { return frozenSource(track).isValid(); }
inline juce::ValueTree takeStack(const te::Clip& clip) { return clip.state.getChildWithName("AFM_TAKE_STACK"); }
inline constexpr int maxAudioTakes = 1024;
var takeStackSnapshot(te::Clip&);
juce::File takeFile(te::Edit&, const juce::ValueTree&);
void setTakeCompGain(te::AudioClipBase&, float);
inline void requireEditableClips(const te::AudioTrack& track) {
    require(!isFrozenTrack(track), "Unfreeze the track to edit clips");
}
bool canFreezeTrack(te::AudioTrack&);
var frozenTrackSnapshot(te::AudioTrack&);
juce::Array<te::Plugin*> pluginsToFreeze(te::AudioTrack&, bool sourceOnly);
inline constexpr auto outputRouteProperty = "AFM_OUTPUT";
inline constexpr auto staticSendProperty = "AFM_STATIC_SEND";
void beginParameterEdit(te::Edit&, std::function<void()> afterRefresh = {}, te::Plugin* target = nullptr);
void endParameterEdit(te::Edit&, std::function<void()> afterRefresh = {}, te::Plugin* target = nullptr);
void prepareTrackOutputs(te::Edit&);
bool prepareOfflineAudioProxies(te::Edit&);
void syncTrackOutputs(te::Edit&);
int nextReturnBus(te::Edit&);
void addReturnInput(te::AudioTrack&, int);
void removeTrackRoutes(te::AudioTrack&);
juce::Array<var> sendSnapshot(te::AudioTrack&);
te::AudioTrack* sendDestination(te::AuxSendPlugin&);
int sidechainChannels(te::Plugin&);
/** Extended sidechain: several source tracks feed one effect's detector, each with its own gain
    and a pre- or post-fader tap. Stored as AFM_SIDECHAIN/SOURCE children of the plugin state; a plugin
    in this mode has no Tracktion sidechainSourceID (the engine hooks build its input instead). */
struct SidechainSource { te::EditItemID track; float gainDb = 0; bool preFader = false; };
std::vector<SidechainSource> extendedSidechainSources(const te::Plugin&);
juce::Array<var> sidechainSourcesJson(te::Plugin&);
void installSidechainEngineHooks();
te::RackInstance* managedInstrumentRack(te::Plugin&);
te::RackInstance* instrumentRackForPlugin(te::Plugin&);
te::Plugin* displayedPlugin(te::Plugin&);
juce::Array<var> instrumentOutputBuses(te::Plugin&, te::Plugin& slot);
var instrumentOutputSource(te::AudioTrack&);
bool activeInstrumentOutput(te::AudioTrack&);
void removeInstrumentRack(te::RackInstance&);
void duplicateInstrumentRacks(te::AudioTrack& original, te::AudioTrack& duplicate);
inline bool isPluginReady(te::Plugin& plugin) {
    if (plugin.isInitialising()) return false;
    if (auto* external = dynamic_cast<te::ExternalPlugin*>(&plugin))
        return external->getAudioPluginInstance() && !external->isInitialisingAsync();
    return true;
}
var builtinStateProperties(te::Plugin&);
void setBuiltinStateProperties(te::Plugin&, const juce::NamedValueSet&, juce::UndoManager*);
juce::ValueTree captureNativeParameters(te::ExternalPlugin&);
void applyNativeParameters(te::ExternalPlugin&, const juce::ValueTree&);
String presetDeviceKey(const te::Plugin&);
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
    if (auto* send = dynamic_cast<te::AuxSendPlugin*>(&plugin); send && !plugin.state.hasProperty(staticSendProperty))
        plugin.state.setProperty(staticSendProperty, send->gain->getCurrentExplicitValue(), plugin.getUndoManager());
    if (auto* cueSend = dynamic_cast<CueSendPlugin*>(&plugin)) {
        if (!plugin.state.hasProperty(staticCueGainProperty))
            plugin.state.setProperty(staticCueGainProperty, cueSend->gain->getCurrentExplicitValue(), plugin.getUndoManager());
        if (!plugin.state.hasProperty(staticCuePanProperty))
            plugin.state.setProperty(staticCuePanProperty, cueSend->pan->getCurrentExplicitValue(), plugin.getUndoManager());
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
// The return input and the input-monitor anchor precede insert effects; sends and the fader follow them.
inline int pluginTailIndex(const te::PluginList& list) {
    for (auto* p : list)
        if (!isUserPlugin(p) && !dynamic_cast<te::AuxReturnPlugin*>(p) && !isInstrumentOutputSlot(*p)
            && p->state[te::IDs::type].toString() != "afm_input_monitor"
            && p->state[te::IDs::type].toString() != "afm_arpeggiator"
            && p->state[te::IDs::type].toString() != "afm_chord_pads") return list.indexOf(p);
    return list.size();
}
inline int pluginInsertIndex(const te::PluginList& list, int index) {
    auto users = userPlugins(list);
    if (index < users.size()) return list.indexOf(users[index]);
    return pluginTailIndex(list);
}
inline te::TimePosition beatTime(const te::Edit& edit, double beat) {
    return edit.tempoSequence.toTime(te::BeatPosition::fromBeats(beat));
}
inline double timeBeat(const te::Edit& edit, te::TimePosition time) {
    return edit.tempoSequence.toBeats(time).inBeats();
}
inline bool usesBeatSourceOffset(const te::Clip& clip) {
    if (auto* midi = dynamic_cast<const te::MidiClip*>(&clip)) return !midi->canUseProxy();
    if (auto* audio = dynamic_cast<const te::AudioClipBase*>(&clip)) return audio->getAutoTempo() || audio->getAutoPitch();
    return false;
}
juce::Array<var> songMarkers(const te::Edit&);
var songMarker(const te::Edit&, const String& id);
var exportMarkerRange(const te::Edit&, const var& params);
struct MeterBar { double start, end; };
MeterBar meterBarAt(const te::TempoSequence&, double beat);
juce::Array<var> timeSignatureMap(const te::Edit&);
juce::Array<var> tempoMap(const te::Edit&);
juce::Array<var> arrangementChains(const te::Edit&);
double offsetBars(const te::Edit&, double beat, int bars);
inline double clipLength(const te::Clip& clip) {
    return timeBeat(clip.edit, clip.getPosition().getEnd()) - timeBeat(clip.edit, clip.getPosition().getStart());
}
juce::Array<var> visibleNotes(te::MidiClip&, const te::MidiList* source = nullptr);
inline const juce::Identifier midiTakeCompType("AFM_MIDI_COMP");
void adoptMidiTakes(te::MidiClip&);
void applyMidiPunch(te::MidiClip&, bool layer);
var midiTakeStackSnapshot(te::MidiClip&, bool includeNotes = false);
void replaceMidiNotes(te::MidiClip&, const juce::Array<var>&, bool resetOffset = true);
var describeClip(te::Clip&, const Session* = nullptr);
var describeTrack(te::AudioTrack&, int index);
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
