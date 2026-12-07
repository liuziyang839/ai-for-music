#include "MidiExpressionEdits.h"
#include "Commands.h"
#include "SmartTempo.h"
#include "AraEdits.h"
#include "AutomationModes.h"
#include "TrackFolders.h"
#include "ChannelStrip.h"
#include "VcaControls.h"
#include "PluginIsolation.h"
#include "PluginManagement.h"
#include "AudioDevices.h"
#include "TrackVersions.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "ParallelRacks.h"
#include "ClipFades.h"
#include "Harmony.h"
#include "DrumRack.h"
#include "BuiltinDynamics.h"
#include "BuiltinSynth.h"
#include "BuiltinMultisample.h"
#include "BuiltinDrumSynth.h"
#include "BuiltinEPiano.h"
#include "BuiltinOrgan.h"
#include "BuiltinPhysMod.h"
#include "BuiltinGranular.h"
#include "BuiltinAnalysis.h"
#include "PitchTune.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Groove.h"
#include "Warp.h"
#include "Articulations.h"
#include "MidiTools.h"
#include "Arpeggiator.h"
#include "ChordPads.h"
#include "AiPlayers.h"
#include "FollowActions.h"
#include "SampleEditor.h"
#include "ScoreSettings.h"

namespace afm {
using namespace juce;
static String colourString(Colour colour) { return "#" + colour.toDisplayString(false).toLowerCase(); }
static var meterSnapshot(const te::Edit& edit, te::TimePosition position) {
    auto cursor = te::createPosition(edit.tempoSequence);
    cursor.set(position);
    const auto meter = cursor.getTimeSignature();
    const auto bar = cursor.getBarsBeats();
    return object({{"bar", bar.bars + 1}, {"beatInBar", bar.beats.inBeats() + 1},
        {"barStartBeat", cursor.getPPQTimeOfBarStart()}, {"numerator", meter.numerator}, {"denominator", meter.denominator}});
}
static var deviceSnapshot(te::Plugin& device, te::Plugin* slot) {
    auto* external = dynamic_cast<te::ExternalPlugin*>(&device);
    const bool blocked = external && !external->getAudioPluginInstance() && isPluginBlocked(*external);
    auto result = object({{"id", device.itemID.toString()}, {"name", device.getName()}, {"manufacturer", external ? external->desc.manufacturerName : "Tracktion"},
        {"type", device.isSynth() ? "instrument" : "effect"}, {"builtin", external == nullptr}, {"enabled", device.isEnabled()},
        {"ready", isPluginReady(device)}, {"error", blocked ? String::fromUTF8("已在黑名单中") : external ? external->getLoadError() : String()}, {"hasEditor", !blocked},
        {"drumRack", isDrumRack(device)}, {"presetKey", presetDeviceKey(device)},
        {"sidechainChannels", slot ? sidechainChannels(device) : 0}, {"sidechainSourceId", device.getSidechainSourceID().isValid()
            ? var(device.getSidechainSourceID().toString()) : sidechainSourcesJson(device).isEmpty() ? var() : sidechainSourcesJson(device)[0]["trackId"]},
        {"sidechainSources", sidechainSourcesJson(device)}, {"outputBuses", slot ? instrumentOutputBuses(device, *slot) : Array<var>{}}});
    if (external) result.getDynamicObject()->setProperty("isolation", pluginIsolationStatus(*external));
    if (blocked) result.getDynamicObject()->setProperty("errorCode", "plugin_blocked");
    if (isBuiltinDynamics(device) || isBuiltinAnalysis(device) || isPitchTune(device) || isModernSampler(device) || isBuiltinSynth(device)) {
        result.getDynamicObject()->setProperty("builtinType", device.getPluginType());
        result.getDynamicObject()->setProperty("manufacturer", "AI for Music");
        if (isModernSampler(device)) result.getDynamicObject()->setProperty("sampler", samplerSnapshot(device));
    }
    if (isBuiltinMultisample(device)) {
        result.getDynamicObject()->setProperty("builtinType", device.getPluginType());
        result.getDynamicObject()->setProperty("manufacturer", "AI for Music");
        result.getDynamicObject()->setProperty("multisample", builtinMultisampleSnapshot(device));
    }
    if (isBuiltinDrumSynth(device)) {
        result.getDynamicObject()->setProperty("builtinType", device.getPluginType());
        result.getDynamicObject()->setProperty("manufacturer", "AI for Music");
    }
    if (isBuiltinEPiano(device)) {
        result.getDynamicObject()->setProperty("builtinType", device.getPluginType());
        result.getDynamicObject()->setProperty("manufacturer", "AI for Music");
    }
    if (isBuiltinOrgan(device)) {
        result.getDynamicObject()->setProperty("builtinType", device.getPluginType());
        result.getDynamicObject()->setProperty("manufacturer", "AI for Music");
    }
    if (isBuiltinPhysMod(device)) {
        result.getDynamicObject()->setProperty("builtinType", device.getPluginType());
        result.getDynamicObject()->setProperty("manufacturer", "AI for Music");
    }
    if (isBuiltinGranular(device)) {
        result.getDynamicObject()->setProperty("builtinType", device.getPluginType());
        result.getDynamicObject()->setProperty("manufacturer", "AI for Music");
    }
    return result;
}

static Array<var> pluginSnapshot(const te::PluginList& list) {
    Array<var> plugins;
    for (auto* slot : userPlugins(list)) {
        if (auto* rack = parallelRack(*slot)) {
            Array<var> branches;
            for (const auto& branch : parallelBranches(*rack)) {
                Array<var> devices;
                for (auto* device : branch.devices) devices.add(deviceSnapshot(*device, nullptr));
                auto row = object({{"id", branch.id()}, {"name", branch.name()}, {"gainDb", staticGain(branch.mix)},
                    {"pan", staticPan(branch.mix)}, {"muted", branch.muted()}, {"solo", branch.solo()}, {"devices", devices},
                    {"gainParam", branch.id() + ":" + branch.mix->volParam->paramID},
                    {"panParam", branch.id() + ":" + branch.mix->panParam->paramID},
                    {"gainAutomated", branch.mix->volParam->hasAutomationPoints()}, {"panAutomated", branch.mix->panParam->hasAutomationPoints()}});
                if (parallelRackKind(*rack) == "instrument")
                    row.getDynamicObject()->setProperty("zone", describeRackZones(storedRackZones(branch.filter)));
                branches.add(row);
            }
            auto row = object({{"id", rack->itemID.toString()}, {"name", rack->getName()}, {"manufacturer", "AI for Music"},
                {"type", parallelRackKind(*rack)}, {"builtin", true}, {"enabled", rack->isEnabled()},
                {"ready", true}, {"error", ""}, {"hasEditor", false}, {"branches", branches}});
            if (parallelRackKind(*rack) == "instrument") {
                const auto* selector = rackSelector(*rack);
                row.getDynamicObject()->setProperty("selector", object({
                    {"position", selector ? roundToInt((float)selector->value * 127.0f) : 0},
                    {"param", selector ? var(rackSelectorTarget(*rack)) : var()},
                    {"automated", selector && selector->hasAutomationPoints()}}));
            }
            plugins.add(row);
        } else if (auto* device = displayedPlugin(*slot)) plugins.add(deviceSnapshot(*device, slot));
    }
    return plugins;
}
var Session::transportSnapshot() const {
    auto& transport = edit->getTransport();
    auto position = jmax(te::TimePosition{}, transport.getPosition());
    auto audition = chainPlaybackSnapshot();
    return object({{"playing", transport.isPlaying() || audition.isObject()}, {"recording", transport.isRecording()},
        {"chainPlayback", audition}, {"scenePlayback", scenePlaybackSnapshot()}, {"effectiveGains", vcaEffectiveGains(*edit)},
        {"vcaGainLimited", vcaGainLimits(*edit)},
        {"punchPhase", punchPhase()}, {"countIn", countInSnapshot()},
        {"positionBeats", timeBeat(*edit, position)}, {"positionSeconds", position.inSeconds()},
        {"meter", meterSnapshot(*edit, position)},
        {"bpm", edit->tempoSequence.getBpmAt(position)}});
}
var describeClip(te::Clip& c, const Session* session) {
    const auto pos = c.getPosition();
    auto* mc = dynamic_cast<te::MidiClip*>(&c);
    auto item = object({{"id", c.itemID.toString()}, {"name", c.getName()}, {"type", mc ? "midi" : "audio"},
        {"color", colourString(c.getColour())}, {"startBeat", timeBeat(c.edit, pos.getStart())}, {"lengthBeats", clipLength(c)},
        {"offsetBeats", c.getOffsetInBeats().inBeats()}, {"muted", c.isMuted()},
        // Compatibility with pre-bridge clients.
        {"startSeconds", pos.getStart().inSeconds()}, {"lengthSeconds", pos.getLength().inSeconds()}});
    if (mc) {
        item.getDynamicObject()->setProperty("seed", (int64)midiClipSeed(*mc));
        item.getDynamicObject()->setProperty("scale", clipScaleSettings(*mc));
        if (auto player = playerSnapshot(c); player.isObject()) item.getDynamicObject()->setProperty("player", player);
        item.getDynamicObject()->setProperty("notes", visibleNotes(*mc));
        item.getDynamicObject()->setProperty("controllers", midiControllerSnapshot(*mc));
        item.getDynamicObject()->setProperty("looped", mc->isLooping());
        if (mc->isLooping()) {
            Array<var> sourceNotes;
            for (const auto* note : mc->getSequence().getNotes()) {
                auto sn = object({
                    {"pitch", note->getNoteNumber()}, {"startBeat", note->getStartBeat().inBeats()},
                    {"lengthBeats", note->getLengthBeats().inBeats()}, {"velocity", note->getVelocity()}, {"muted", note->isMute()}});
                if (note->state.hasProperty("AFM_CHANCE") && std::abs((double)note->state["AFM_CHANCE"] - 1.0) > 1e-9)
                    sn.getDynamicObject()->setProperty("chance", std::clamp((double)note->state["AFM_CHANCE"], 0.0, 1.0));
                if (note->state.hasProperty("AFM_VELOCITY_RANGE") && (int)note->state["AFM_VELOCITY_RANGE"] != 0)
                    sn.getDynamicObject()->setProperty("velocityRange", std::clamp((int)note->state["AFM_VELOCITY_RANGE"], -127, 127));
                sourceNotes.add(sn);
            }
            item.getDynamicObject()->setProperty("sourceNotes", sourceNotes);
            item.getDynamicObject()->setProperty("loopStartBeat", mc->getLoopStartBeats().inBeats());
            item.getDynamicObject()->setProperty("loopLengthBeats", mc->getLoopLengthBeats().inBeats());
        }
        item.getDynamicObject()->setProperty("midiChannel", jmax(1, mc->getMidiChannel().getChannelNumber()));
        if (auto lane = articulationLane(*mc); lane.isObject())
            item.getDynamicObject()->setProperty("articulations", lane);
        if (auto part = harmonyPartSnapshot(c); part.isObject())
            item.getDynamicObject()->setProperty("harmonyPart", part);
        if (c.state.hasProperty(drumPatternProperty))
            item.getDynamicObject()->setProperty("drumPatternId", c.state[drumPatternProperty]);
        if (c.state.hasProperty(patternProperty))
            item.getDynamicObject()->setProperty("patternId", c.state[patternProperty]);
        if (c.state.hasProperty(patternInstanceProperty))
            item.getDynamicObject()->setProperty("patternInstanceId", c.state[patternInstanceProperty]);
        if (auto takes = midiTakeStackSnapshot(*mc); takes.isObject())
            item.getDynamicObject()->setProperty("midiTakeStack", takes);
    } else {
        item.getDynamicObject()->setProperty("file", c.getCurrentSourceFile().getFullPathName());
        if (auto* ac = dynamic_cast<te::AudioClipBase*>(&c)) {
            item.getDynamicObject()->setProperty("gainDb", ac->getGainDB());
            if (ac->isUsingARA() || ac->araPluginDescription.get().name.isNotEmpty())
                item.getDynamicObject()->setProperty("ara", araClipSummary(*ac));
            describeAudioFades(*ac, *item.getDynamicObject());
            describeAudioProcess(*ac, *item.getDynamicObject());
        }
        if (auto* wave = dynamic_cast<te::WaveAudioClip*>(&c); wave && !wave->getClipSlot() && !wave->hasAnyTakes() && !takeStack(c).isValid()) {
            auto sample = sampleEditor::describeClip(*wave, session);
            item.getDynamicObject()->setProperty("sampleEdits", sample["sampleEdits"]);
            sample.getDynamicObject()->removeProperty("sampleEdits");
            sample.getDynamicObject()->removeProperty("clipId");
            item.getDynamicObject()->setProperty("sampleEditor", sample);
        }
        if (auto takes = takeStackSnapshot(c); takes.isObject()) item.getDynamicObject()->setProperty("takeStack", takes);
        if (auto warp = warpState(c); warp.isValid())
            item.getDynamicObject()->setProperty("warp", object({{"version", warp["version"]}, {"anchorCount", warp.getNumChildren()}}));
    }
    if (auto smartTempo = smartTempoSummary(c); smartTempo.isObject())
        item.getDynamicObject()->setProperty("smartTempo", smartTempo);
    return item;
}

var describeTrack(te::AudioTrack& track, int index) {
    auto* t = &track;
    static const uint32 palette[] = {0xffe8913a, 0xff5a7fe0, 0xff8cc84b, 0xff3fa9d8, 0xffd86cb4, 0xffe5c443, 0xff9b6ee0, 0xff3fbf9a};
    const auto trackColour = t->getColour().isTransparent() || t->getColour().getBrightness() < 0.05f
        ? Colour(palette[index % 8]) : t->getColour();
    bool instrument = isInstrumentTrack(*t);
    for (auto* c : t->getClips()) instrument |= dynamic_cast<te::MidiClip*>(c) != nullptr;
    auto* volume = t->getVolumePlugin();
    const auto* destination = t->getOutput().getDestinationTrack();
    const String kind = isVcaTrack(*t) ? "vca" : isFolderTrack(*t) ? "folder" : isInstrumentOutputTrack(*t) ? "instrument_output" : isGroupTrack(*t) ? "group"
        : isReturnTrack(*t) ? "return" : instrument ? "instrument" : "audio";
    auto trackState = object({{"id", t->itemID.toString()}, {"name", t->getName()}, {"color", colourString(trackColour)},
        {"kind", kind}, {"enabled", t->isProcessing(false)}, {"muted", t->isMuted(false)}, {"solo", t->isSolo(false)},
        {"outputId", destination ? destination->itemID.toString() : "master"}, {"sends", sendSnapshot(*t)},
        {"instrumentOutput", instrumentOutputSource(*t)},
        {"canFreeze", canFreezeTrack(*t)}, {"frozen", frozenTrackSnapshot(*t)},
        {"monitor", t->state.getProperty("AFM_INPUT_MONITOR", "auto")}, {"armed", (bool)t->state["AFM_ARMED"]}, {"input", t->state["AFM_INPUT"].toString().isEmpty() ? var() : t->state["AFM_INPUT"]},
        {"gainDb", staticGain(volume)}, {"pan", staticPan(volume)},
        {"polarityInverted", volume ? volume->polarity.get() : false},
        {"delayMs", trackDelayMs(*t)}, {"soloSafe", isSoloSafe(*t)},
        {"gainAutomated", volume && volume->volParam->hasAutomationPoints()}, {"panAutomated", volume && volume->panParam->hasAutomationPoints()},
        {"automationMode", automationMode(*t)}, {"automationWriting", automationWriting(*t)},
        {"automation", automationSnapshot(*t)}, {"plugins", pluginSnapshot(t->pluginList)}});
    if (track.state.hasProperty("AFM_MPE_ENABLED"))
        trackState.getDynamicObject()->setProperty("mpe", trackMpeSnapshot(track));
    if (t->state.hasProperty("AFM_TRACK_HEIGHT"))
        trackState.getDynamicObject()->setProperty("height", (int)t->state["AFM_TRACK_HEIGHT"]);
    describeFolder(*t,trackState);
    trackState.getDynamicObject()->setProperty("arpeggiator", arpeggiatorSettings(*t));
    if (hasChordPadsPreset(*t))
        trackState.getDynamicObject()->setProperty("chordPads", chordPadsSettings(*t));
    describeVca(*t, trackState);
    if (auto rack = drumRackSnapshot(*t); rack.isObject()) trackState.getDynamicObject()->setProperty("drumRack", rack);
    if (auto versions = trackVersionIndicator(*t); versions.isObject())
        trackState.getDynamicObject()->setProperty("trackVersions", versions);
    if (const auto count = trackMacros(*t).size(); count > 0)
        trackState.getDynamicObject()->setProperty("macroCount", count);
    if (const auto modCount = trackModulators(*t).size(); modCount > 0)
        trackState.getDynamicObject()->setProperty("modulatorCount", modCount);
    if (auto map = articulationMap(*t); !map.isEmpty())
        trackState.getDynamicObject()->setProperty("articulationMap", map);
    return trackState;
}

var Session::snapshot() {
    const ScopedValueSetter<bool> operation(requestActive, true);
    for (auto plugin : te::getAllPlugins(*edit, true))
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plugin)) updatePluginCrashHistory(*external);
    for (auto& job : jobs) updateJob(*job);
    Array<var> tracks;
    double length = 0;
    int index = 0;
    for (auto* t : te::getAudioTracks(*edit)) {
        auto row = describeTrack(*t, index++);
        Array<var> clips;
        for (auto* c : t->getClips()) {
            clips.add(describeClip(*c, this));
            length = jmax(length, timeBeat(*edit, c->getPosition().getEnd()));
        }
        row.getDynamicObject()->setProperty("clips", clips);
        tracks.add(row);
    }
    auto state = snapshotHeader(length);
    state.getDynamicObject()->setProperty("tracks", tracks);
    return state;
}
var Session::snapshotHeader(double length, bool incremental) {
    const bool globals = !incremental || syncGlobalsDirty || !syncHeader.isObject();
    Array<var> jobList;
    for (auto& job : jobs) jobList.add(object({{"jobId", job->id}, {"kind", job->kind}, {"running", !job->collected}, {"result", job->result}}));
    const auto markers = globals ? songMarkers(*edit) : *syncHeader["markers"].getArray();
    if ((bool)edit->state["AFM_MARKERS_EXTEND_LENGTH"])
        for (const auto& marker : markers)
            if (!marker["endBeat"].isVoid()) length = std::max(length, (double)marker["endBeat"]);
    auto* audioDevice = engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
    auto& transport = edit->getTransport();
    auto loop = transport.getLoopRange();
    auto* ts = edit->tempoSequence.getTimeSig(0);
    auto volume = edit->getMasterVolumePlugin();
    const auto manifest = isScratch() ? String() : projectManifest.getFullPathName();
    Array<var> inputs;
    for (auto* input : availableInputs()) {
        auto description = object({{"id", input->getDeviceID()}, {"name", input->getName()},
            {"type", input->isMidi() ? "midi" : "audio"}});
        if (auto* wave = dynamic_cast<te::WaveInputDevice*>(input)) {
            // The driver's own names for the jacks (an interface's "IN 1", "IN 2 Hi-Z"...), so the picker can say
            // which socket a choice records from, not only its channel number.
            const auto hardwareNames = audioDevice ? audioDevice->getInputChannelNames() : StringArray();
            Array<var> channels, channelNames;
            for (const auto& channel : wave->getChannels()) {
                channels.add(channel.indexInDevice + 1);
                channelNames.add(hardwareNames[channel.indexInDevice].trim());
            }
            description.getDynamicObject()->setProperty("channels", channels);
            description.getDynamicObject()->setProperty("channelNames", channelNames);
        }
        inputs.add(description);
    }
    return object({{"recovery", recoveryStatus()}, {"project", projectState()}, {"projectPath", manifest}, {"projectName", isScratch() ? String::fromUTF8("未命名") : projectFolder.getFileName()},
        {"audioDevice", audioDevice ? audioDevice->getName() : String()},
        {"audioDeviceType", audioDevice ? audioDevice->getTypeName() : String()},
        {"audioOutputIsVirtual", isVirtualAudioOutput(engine.getDeviceManager().deviceManager.getAudioDeviceSetup().outputDeviceName)},
        {"sampleRate", audioDevice ? audioDevice->getCurrentSampleRate() : 0.0},
        {"bufferSize", audioDevice ? audioDevice->getCurrentBufferSizeSamples() : 0}, {"aiEndpoint", aiEndpoint},
        {"revision", revision}, {"bpm", edit->tempoSequence.getTempo(0)->getBpm()},
        {"presetLibraryRevision", presetLibraryRevision},
        {"timeSig", object({{"numerator", ts->numerator.get()}, {"denominator", ts->denominator.get()}})},
        {"timeSignatureMap", globals ? var(timeSignatureMap(*edit)) : syncHeader["timeSignatureMap"]}, {"tempoMap", globals ? var(tempoMap(*edit)) : syncHeader["tempoMap"]}, {"markers", markers},
        {"currentBpm", edit->tempoSequence.getBpmAt(transport.getPosition())},
        {"meter", meterSnapshot(*edit, transport.getPosition())},
        {"loop", object({{"enabled", transport.looping.get()}, {"startBeat", timeBeat(*edit, loop.getStart())}, {"endBeat", timeBeat(*edit, loop.getEnd())}})},
        {"punch", punchSnapshot()}, {"countIn", countInSnapshot()}, {"midiCycleMode", midiCycleMode()},
        {"chains", globals ? var(arrangementChains(*edit)) : syncHeader["chains"]}, {"chainPlayback", chainPlaybackSnapshot()},
        {"scenes", globals ? var(sceneLibrarySnapshot()) : syncHeader["scenes"]},
        {"sceneFollowSeed", (int64)projectFollowSeed(*edit)},
        {"scenePlayback", scenePlaybackSnapshot()},
        {"midiEditor", globals ? midiEditorSettings(*edit) : syncHeader["midiEditor"]},
        {"harmony", globals ? var(harmonySnapshot(*edit)) : syncHeader["harmony"]},
        {"score", globals ? scoreSettings::snapshot(*this) : syncHeader["score"]},
        {"drumPatterns", globals ? var(drumPatternsSnapshot(*edit)) : syncHeader["drumPatterns"]},
        {"patterns", globals ? var(patternsSnapshot(*edit)) : syncHeader["patterns"]},
        {"grooves", globals ? var(grooveSummaries(*edit)) : syncHeader["grooves"]},
        {"metronome", edit->clickTrackEnabled.get()}, {"metronomeAccent", edit->clickTrackEmphasiseBars.get()},
        {"metronomeTarget", metronomeTargetSnapshot(*edit)},
        {"cues", globals ? var(cuesSnapshot(*edit)) : syncHeader["cues"]},
        {"cueListen", cueListen.isEmpty() ? var() : var(cueListen)},
        {"recordingNotice", recordingNotice},
        {"takePreview", takePreview.isPlaying() ? takePreviewState : var()},
        {"midiTakePreview", midiTakePreview && transport.isPlaying() ? midiTakePreview->state : var()},
        {"mixAudition", mixAuditionSnapshot()},
        {"undo", edit->getUndoManager().getUndoDescription()}, {"redo", edit->getUndoManager().getRedoDescription()},
        {"canUndo", edit->getUndoManager().canUndo()}, {"canRedo", edit->getUndoManager().canRedo()},
        {"playing", transport.isPlaying()}, {"recording", transport.isRecording()}, {"inputs", inputs}, {"positionSeconds", jmax(0.0, transport.getPosition().inSeconds())},
        {"positionBeats", jmax(0.0, timeBeat(*edit, transport.getPosition()))}, {"lengthBeats", length},
        {"master", object({{"gainDb", staticGain(volume.get())}, {"pan", staticPan(volume.get())},
            {"polarityInverted", volume ? volume->polarity.get() : false},
            {"gainAutomated", volume->volParam->hasAutomationPoints()}, {"panAutomated", volume->panParam->hasAutomationPoints()},
            {"plugins", pluginSnapshot(edit->getMasterPluginList())}})}, {"jobs", jobList}});
}
}
