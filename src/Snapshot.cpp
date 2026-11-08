#include "Commands.h"
#include "TrackVersions.h"
#include "TrackMacros.h"
#include "ClipFades.h"
#include "Harmony.h"
#include "DrumRack.h"
#include "DrumPattern.h"
#include "Groove.h"
#include "Warp.h"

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
static Array<var> pluginSnapshot(const te::PluginList& list) {
    Array<var> plugins;
    for (auto* slot : userPlugins(list)) if (auto* p = displayedPlugin(*slot)) {
        auto* ext = dynamic_cast<te::ExternalPlugin*>(p);
        const bool ready = isPluginReady(*p);
        plugins.add(object({{"id", p->itemID.toString()}, {"name", p->getName()}, {"manufacturer", ext ? ext->desc.manufacturerName : "Tracktion"},
            {"type", p->isSynth() ? "instrument" : "effect"}, {"builtin", ext == nullptr}, {"enabled", p->isEnabled()},
            {"ready", ready}, {"error", ext ? ext->getLoadError() : String()}, {"hasEditor", true},
            {"drumRack", isDrumRack(*p)},
            {"presetKey", presetDeviceKey(*p)},
            {"sidechainChannels", sidechainChannels(*p)}, {"sidechainSourceId", p->getSidechainSourceID().isValid()
                ? var(p->getSidechainSourceID().toString()) : var()}, {"outputBuses", instrumentOutputBuses(*p, *slot)}}));
    }
    return plugins;
}
var Session::transportSnapshot() const {
    auto& transport = edit->getTransport();
    auto position = transport.getPosition();
    auto audition = chainPlaybackSnapshot();
    return object({{"playing", transport.isPlaying() || audition.isObject()}, {"recording", transport.isRecording()},
        {"chainPlayback", audition}, {"scenePlayback", scenePlaybackSnapshot()},
        {"punchPhase", punchPhase()},
        {"positionBeats", timeBeat(*edit, position)}, {"positionSeconds", position.inSeconds()},
        {"meter", meterSnapshot(*edit, position)},
        {"bpm", edit->tempoSequence.getBpmAt(position)}});
}
var describeClip(te::Clip& c) {
    const auto pos = c.getPosition();
    auto* mc = dynamic_cast<te::MidiClip*>(&c);
    auto item = object({{"id", c.itemID.toString()}, {"name", c.getName()}, {"type", mc ? "midi" : "audio"},
        {"color", colourString(c.getColour())}, {"startBeat", timeBeat(c.edit, pos.getStart())}, {"lengthBeats", clipLength(c)},
        {"offsetBeats", c.getOffsetInBeats().inBeats()}, {"muted", c.isMuted()},
        // Compatibility with pre-bridge clients.
        {"startSeconds", pos.getStart().inSeconds()}, {"lengthSeconds", pos.getLength().inSeconds()}});
    if (mc) {
        item.getDynamicObject()->setProperty("notes", visibleNotes(*mc));
        item.getDynamicObject()->setProperty("looped", mc->isLooping());
        item.getDynamicObject()->setProperty("midiChannel", jmax(1, mc->getMidiChannel().getChannelNumber()));
        if (auto part = harmonyPartSnapshot(c); part.isObject())
            item.getDynamicObject()->setProperty("harmonyPart", part);
        if (c.state.hasProperty(drumPatternProperty))
            item.getDynamicObject()->setProperty("drumPatternId", c.state[drumPatternProperty]);
        if (auto takes = midiTakeStackSnapshot(*mc); takes.isObject())
            item.getDynamicObject()->setProperty("midiTakeStack", takes);
    } else {
        item.getDynamicObject()->setProperty("file", c.getCurrentSourceFile().getFullPathName());
        if (auto* ac = dynamic_cast<te::AudioClipBase*>(&c)) {
            item.getDynamicObject()->setProperty("gainDb", ac->getGainDB());
            describeAudioFades(*ac, *item.getDynamicObject());
        }
        if (auto takes = takeStackSnapshot(c); takes.isObject()) item.getDynamicObject()->setProperty("takeStack", takes);
        if (auto warp = warpState(c); warp.isValid())
            item.getDynamicObject()->setProperty("warp", object({{"version", warp["version"]}, {"anchorCount", warp.getNumChildren()}}));
    }
    return item;
}

var Session::snapshot() {
    for (auto& job : jobs) updateJob(*job);
    auto* audioDevice = engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
    Array<var> tracks, jobList;
    double length = 0;
    const auto markers = songMarkers(*edit);
    if ((bool)edit->state["AFM_MARKERS_EXTEND_LENGTH"])
        for (const auto& marker : markers)
            if (!marker["endBeat"].isVoid()) length = std::max(length, (double)marker["endBeat"]);
    static const uint32 palette[] = {0xffe8913a, 0xff5a7fe0, 0xff8cc84b, 0xff3fa9d8, 0xffd86cb4, 0xffe5c443, 0xff9b6ee0, 0xff3fbf9a};
    int trackIndex = 0;
    for (auto* t : te::getAudioTracks(*edit)) {
        // Tracks from older projects have no stored colour; give them a stable palette colour.
        const auto trackColour = t->getColour().isTransparent() || t->getColour().getBrightness() < 0.05f
            ? Colour(palette[trackIndex % 8]) : t->getColour();
        ++trackIndex;
        Array<var> clips;
        bool instrument = isInstrumentTrack(*t);
        for (auto* c : t->getClips()) {
            const auto pos = c->getPosition();
            auto* mc = dynamic_cast<te::MidiClip*>(c);
            instrument |= mc != nullptr;
            length = jmax(length, timeBeat(*edit, pos.getEnd()));
            clips.add(describeClip(*c));
        }
        auto* volume = t->getVolumePlugin();
        const auto* destination = t->getOutput().getDestinationTrack();
        const String kind = isInstrumentOutputTrack(*t) ? "instrument_output" : isGroupTrack(*t) ? "group"
            : isReturnTrack(*t) ? "return" : instrument ? "instrument" : "audio";
        auto trackState = object({{"id", t->itemID.toString()}, {"name", t->getName()}, {"color", colourString(trackColour)},
            {"kind", kind}, {"muted", t->isMuted(false)}, {"solo", t->isSolo(false)},
            {"outputId", destination ? destination->itemID.toString() : "master"}, {"sends", sendSnapshot(*t)},
            {"instrumentOutput", instrumentOutputSource(*t)},
            {"canFreeze", canFreezeTrack(*t)}, {"frozen", frozenTrackSnapshot(*t)},
            {"armed", (bool)t->state["AFM_ARMED"]}, {"input", t->state["AFM_INPUT"].toString().isEmpty() ? var() : t->state["AFM_INPUT"]},
            {"gainDb", staticGain(volume)}, {"pan", staticPan(volume)},
            {"automation", automationSnapshot(*t)}, {"clips", clips}, {"plugins", pluginSnapshot(t->pluginList)}});
        if (auto rack = drumRackSnapshot(*t); rack.isObject()) trackState.getDynamicObject()->setProperty("drumRack", rack);
        if (auto versions = trackVersionIndicator(*t); versions.isObject())
            trackState.getDynamicObject()->setProperty("trackVersions", versions);
        if (const auto count = trackMacros(*t).size(); count > 0)
            trackState.getDynamicObject()->setProperty("macroCount", count);
        tracks.add(trackState);
    }
    for (auto& job : jobs) jobList.add(object({{"jobId", job->id}, {"kind", job->kind}, {"running", !job->collected}, {"result", job->result}}));
    auto& transport = edit->getTransport();
    auto loop = transport.getLoopRange();
    auto* ts = edit->tempoSequence.getTimeSig(0);
    auto volume = edit->getMasterVolumePlugin();
    auto manifest = projectFolder.getChildFile("project.aimusic").getFullPathName();
    Array<var> inputs;
    for (auto* input : availableInputs()) inputs.add(object({{"id", input->getDeviceID()}, {"name", input->getName()},
        {"type", input->isMidi() ? "midi" : "audio"}}));
    return object({{"project", manifest}, {"projectPath", manifest}, {"projectName", projectFolder.getFileName()},
        {"audioDevice", audioDevice ? audioDevice->getName() : String()}, {"sampleRate", audioDevice ? audioDevice->getCurrentSampleRate() : 0.0},
        {"bufferSize", audioDevice ? audioDevice->getCurrentBufferSizeSamples() : 0}, {"aiEndpoint", aiEndpoint},
        {"revision", revision}, {"bpm", edit->tempoSequence.getTempo(0)->getBpm()},
        {"presetLibraryRevision", presetLibraryRevision},
        {"timeSig", object({{"numerator", ts->numerator.get()}, {"denominator", ts->denominator.get()}})},
        {"timeSignatureMap", timeSignatureMap(*edit)}, {"tempoMap", tempoMap(*edit)}, {"markers", markers},
        {"currentBpm", edit->tempoSequence.getBpmAt(transport.getPosition())},
        {"meter", meterSnapshot(*edit, transport.getPosition())},
        {"loop", object({{"enabled", transport.looping.get()}, {"startBeat", timeBeat(*edit, loop.getStart())}, {"endBeat", timeBeat(*edit, loop.getEnd())}})},
        {"punch", punchSnapshot()}, {"midiCycleMode", midiCycleMode()},
        {"chains", arrangementChains(*edit)}, {"chainPlayback", chainPlaybackSnapshot()},
        {"scenes", sceneLibrarySnapshot()}, {"scenePlayback", scenePlaybackSnapshot()},
        {"harmony", harmonySnapshot(*edit)},
        {"drumPatterns", drumPatternsSnapshot(*edit)},
        {"grooves", grooveSummaries(*edit)},
        {"metronome", edit->clickTrackEnabled.get()}, {"metronomeAccent", edit->clickTrackEmphasiseBars.get()},
        {"recordingNotice", recordingNotice},
        {"takePreview", takePreview.isPlaying() ? takePreviewState : var()},
        {"midiTakePreview", midiTakePreview && transport.isPlaying() ? midiTakePreview->state : var()},
        {"undo", edit->getUndoManager().getUndoDescription()}, {"redo", edit->getUndoManager().getRedoDescription()},
        {"canUndo", edit->getUndoManager().canUndo()}, {"canRedo", edit->getUndoManager().canRedo()},
        {"playing", transport.isPlaying()}, {"recording", transport.isRecording()}, {"inputs", inputs}, {"positionSeconds", transport.getPosition().inSeconds()},
        {"positionBeats", timeBeat(*edit, transport.getPosition())}, {"lengthBeats", length},
        {"master", object({{"gainDb", staticGain(volume.get())}, {"pan", staticPan(volume.get())},
            {"plugins", pluginSnapshot(edit->getMasterPluginList())}})}, {"tracks", tracks}, {"jobs", jobList}});
}
}
