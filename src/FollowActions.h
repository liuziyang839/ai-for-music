#pragma once
#include "Timeline.h"

namespace afm {

enum class FollowActionKind : uint8_t {
    None = 0,
    Stop,
    Again,
    Previous,
    Next,
    First,
    Last,
    Any,
    Other,
    Jump
};

enum class FollowQuantizeKind : uint8_t {
    None = 0,
    Bar,
    Beat,
    Half
};

FollowActionKind parseFollowAction(const String& text);
String followActionName(FollowActionKind kind);
FollowQuantizeKind parseFollowQuantize(const String& text);
String followQuantizeName(FollowQuantizeKind kind);

uint32_t projectFollowSeed(const te::Edit& edit) noexcept;
void setProjectFollowSeed(te::Edit& edit, uint32_t seed, juce::UndoManager* um);
uint32_t nextRandomSeed(uint32_t previousSeed) noexcept;

uint32_t midiClipSeed(const te::MidiClip& clip) noexcept;
void setMidiClipSeed(te::MidiClip& clip, uint32_t seed, juce::UndoManager* um);

var describeCellFollow(const te::Clip& clip);
var describeSceneFollow(const juce::ValueTree& sceneState);

void stripFollowActionState(juce::ValueTree& clipState);
bool shouldRenderSceneSlots(const te::Edit& edit) noexcept;

void registerFollowEdit(te::Edit& edit);
void unregisterFollowEdit(te::Edit& edit);
void publishFollowActionPlan(te::Edit& edit);

void notifyFollowSceneLaunched(te::Edit& edit, int sceneIndex, double launchEditBeat, std::optional<te::MonotonicBeat> targetMono);
void notifyFollowCellLaunched(te::Edit& edit, te::EditItemID trackId, int slotIndex, double launchEditBeat, std::optional<te::MonotonicBeat> targetMono);
void notifyFollowStopped(te::Edit& edit, std::optional<te::EditItemID> onlyTrackId, std::optional<te::MonotonicBeat> targetMono);
void resetFollowRuntime(te::Edit& edit);

String activeFollowSceneId(const te::Edit& edit);
bool hasActiveScenePlayback(const te::Edit& edit, const te::AudioTrack* onlyTrack = nullptr) noexcept;
double defaultSceneRenderEndBeat(const te::Edit& edit, double startBeat, const String& explicitSceneId = {}, const te::AudioTrack* onlyTrack = nullptr);
juce::ValueTree buildSceneRenderState(const te::Edit& edit, double startBeat, const String& explicitSceneId = {}, const String& explicitTrackId = {});
void writeSceneRenderMetadata(const juce::File& snapshotFile, const juce::ValueTree& sceneRender);

void prepareFollowLauncherBlock(te::Edit& edit, te::ProcessState& ps, juce::Range<int64_t> referenceSampleRange, bool forRendering);

var executeFollowSet(Session& session, const var& params);
var executeFollowSeed(Session& session, const var& params);
var executeMidiNoteChanceSet(Session& session, const var& params);

} // namespace afm
