#pragma once
#include "Session.h"

namespace afm {
struct ParallelBranch {
    te::VolumeAndPanPlugin* mix = nullptr;
    te::VolumeAndPanPlugin* gate = nullptr;
    juce::Array<te::Plugin*> devices;
    te::Plugin* filter = nullptr;
    String id() const;
    String name() const;
    bool muted() const;
    bool solo() const;
};

te::RackInstance* parallelRack(te::Plugin&);
te::RackInstance* parallelRackForPlugin(te::Plugin&);
bool isParallelRackMember(const te::Plugin&);
te::AudioTrack* deviceOwnerTrack(te::Plugin&);
bool isInstrumentSlot(te::Plugin&);
String parallelRackKind(const te::RackInstance&);
te::MacroParameter* rackSelector(te::RackInstance&);
String rackSelectorTarget(const te::RackInstance&);
std::vector<ParallelBranch> parallelBranches(te::RackInstance&);
juce::Array<te::Plugin*> soundDevices(te::AudioTrack&);
ParallelBranch findParallelBranch(te::RackInstance&, const String& branchId);

te::RackInstance& insertParallelRack(te::PluginList&, int slot, const String& kind, const String& name);
ParallelBranch addParallelBranch(te::RackInstance&, const String& name, float db, float pan, bool muted, bool solo);
void validateParallelDevices(const String& kind, const juce::Array<te::Plugin*>&);
void setParallelDevices(te::RackInstance&, const ParallelBranch&, const juce::Array<te::Plugin*>&);
void rebuildParallelRack(te::RackInstance&);
void removeParallelRack(te::RackInstance&);
void removeTrackParallelRacks(te::AudioTrack&);
void duplicateParallelRacks(te::AudioTrack& original, te::AudioTrack& duplicate);
void removeParallelDevice(te::RackInstance&, te::Plugin&);
void moveParallelDevice(te::RackInstance&, te::Plugin&, const String& branchId, int index);
}
