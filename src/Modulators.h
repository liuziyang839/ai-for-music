#pragma once
#include "Session.h"

namespace afm {

void installModulatorEngineHooks();

struct TrackModulatorItem;
juce::ReferenceCountedArray<te::Modifier> trackModulators(te::AudioTrack&);
juce::Array<var> modulatingModulatorIds(te::AudioTrack& ownerTrack, const te::Plugin& device, const String& parameterId);
juce::Array<var> modulatingModulatorIdsForMacro(te::AudioTrack& ownerTrack, const String& macroId);
bool isModulatedByTrackModulator(te::AudioTrack& ownerTrack, const te::Plugin& device, const String& parameterId);

void addModulatorAutomationTargets(te::AudioTrack&, std::vector<struct AutomationTarget>&);
bool isModulatorAutomationParam(const te::AutomatableParameter&);

void refreshTrackModulatorTargets(te::AudioTrack&);
void removeMacroModulatorAssignments(te::AudioTrack&, const String& macroId);

std::vector<std::pair<te::EditItemID, te::AudioTrack*>> modulatorSidechainEdges(te::Edit&);
void removeModulatorRoutesToTrack(te::AudioTrack& removed);

juce::ValueTree saveModulatorBank(te::AudioTrack&);
void validateModulatorBank(const juce::ValueTree&, const te::Plugin::Array&, int macroCount);
void loadModulatorBank(te::AudioTrack&, const juce::ValueTree&, const te::Plugin::Array&, juce::Array<var>& warnings);
void remapRackModulatorSources(te::AudioTrack& original, te::AudioTrack& duplicate, const juce::Array<te::Plugin*>&);

struct ModulatorLiveResolved {
    te::Modifier::Ptr modulator;
    te::AutomatableParameter::Ptr settingParam;
    te::AutomatableParameter::ModifierAssignment::Ptr depthAssignment;
    te::AutomatableParameter::Ptr targetParam;
    String settingName;
    double minVal = 0.0, maxVal = 1.0;
    std::optional<float> initialValue;
};
std::vector<ModulatorLiveResolved> resolveModulatorLiveTargets(Session&, const var& params);
void applyModulatorDepthAssignment(te::AutomatableParameter::ModifierAssignment&, te::AutomatableParameter* targetParam, float depth);

} // namespace afm
