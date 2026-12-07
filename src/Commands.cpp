#include "RecordingInput.h"
#include "Commands.h"
#include "BuiltinMultisample.h"
#include "BuiltinGranular.h"
#include "AudioClipEdits.h"
#include "ProjectLifecycle.h"
#include "TextSave.h"
#include "ScoreSettings.h"
#include "ScoreFileSave.h"
#include "CueMix.h"
#include "BuiltinContinuity.h"
#include "MultiPattern.h"
#include "TrackVersions.h"
#include "TrackMacros.h"
#include "ParallelRacks.h"
#include "MidiExchange.h"
#include "AutomationModes.h"
#include "TrackFolders.h"
#include "VcaControls.h"
#include "MidiMapping.h"
#include "MidiControllers.h"
#include "MidiTools.h"
#include "MidiExpressionEdits.h"
#include "LogicalEditor.h"
#include "Arpeggiator.h"
#include "ChordPads.h"
#include "AraEdits.h"
#include "AiPlayers.h"
#include "FollowActions.h"

namespace afm {
using namespace juce;
var fontOutlines(const var&);

var Session::execute(const String& method, const var& p) {
    if (edit && isScratch() && !isReadOnly(method) && !projectHub::handles(method)
        && !method.startsWith("project.") && !method.startsWith("startup.") && !method.startsWith("template.")
        && method != "app.quit") {
        // JUCE treats a nonexistent edit path as a directory when making a
        // relative media reference. Keep a private anchor after the first edit.
        const auto anchor = projectFolder.getChildFile(".session-path");
        if (!anchor.existsAsFile()) require(anchor.create().wasOk(), "Cannot prepare scratch media storage");
    }
    if (projectHub::handles(method)) return projectHub::command(*this, method, p);
    if (method == "batch.apply") return executeBatch(p);
    if (method == "tomi.export") return executeTomiExport(p);
    if ((method.startsWith("project.") && method != "project.key") || method.startsWith("startup.")
        || method.startsWith("template.") || method == "templates.list" || method == "app.quit")
        return executeProject(method, p);
    if (method == "file.save_text") {
        require(juce::JUCEApplicationBase::getCommandLineParameterArray().contains("--test-inputs"), "Text save requires the desktop save dialog");
        textSaveExtension(p);
        if (!p.hasProperty("testPath") || p["testPath"].toString().isEmpty()) return object({{"cancelled", true}});
        const auto path = stringField(p, "testPath");
        require(File::isAbsolutePath(path), "Test path must be absolute");
        return saveTextFile(*this, p, File(path));
    }
    if (method == "file.save_binary" || method == "file.save_score_batch") {
        require(JUCEApplicationBase::getCommandLineParameterArray().contains("--test-inputs"), "Score export requires the desktop save dialog");
        if (!p.hasProperty("testPath") || p["testPath"].toString().isEmpty()) return object({{"cancelled", true}});
        const auto path = stringField(p, "testPath");
        require(File::isAbsolutePath(path), "Test path must be absolute");
        return method == "file.save_binary" ? scoreFiles::save(*this, scoreFiles::decode(p, true), File(path), false)
            : scoreFiles::saveBatch(*this, scoreFiles::decodeBatch(p), File(path), false);
    }
    if (method == "font.outlines") return fontOutlines(p);
    if (method.startsWith("score.")) return scoreSettings::command(*this, method, p);
    if (method.startsWith("mix.")) return executeMixAssistant(method, p);
    if (method.startsWith("players.")) return aiPlayers->command(method, p);
    if (method.startsWith("stems.")) return executeSeparation(method, p);
    if (method.startsWith("analysis.")) return executeAnalysis(method, p);
    if (method.startsWith("pitch.")) return executePitch(method, p);
    if (method.startsWith("ara.")) return araCommand(*this, method, p);
    if (method.startsWith("arp.")) return arpeggiatorCommand(*this, method, p);
    if (method.startsWith("chordpads.")) return chordPadsCommand(*this, method, p);
    if (method == "midi.logical" || method.startsWith("logical."))
        return executeLogicalEditor(*this, method, p);
    if (method == "project.key" || method == "midi.quantize" || method == "midi.restore_timing" || method == "midi.groove_extract"
        || method == "midi.scale_quantize" || method == "midi.humanize" || method == "midi.legato" || method == "midi.velocity" || method == "midi.strum")
        return executeMidiTools(*this, method, p);
    if (method == "midi.cc_set" || method == "midi.cc_clear" || method == "midi.note_expression_set" || method == "track.mpe")
        return executeMidiExpression(*this, method, p);
    if (method == "midi.note_chance_set") return executeMidiNoteChanceSet(*this, p);
    if (method == "clip.merge") return mergeMidiClips(*this, p);
    if (method.startsWith("midi_controller.")) return midiControllers->command(method, p);
    if (method.startsWith("midi_map.") || method.startsWith("test.midi.") || method.startsWith("test.realtime.")) return midiMapping->command(method, p);
    if (method.startsWith("vca.")) return executeVca(method, p);
    if (method.startsWith("folder.")) return executeFolders(method,p);
    if (method == "track.arm" && isFolderTrack(*track(stringField(p,"trackId")))) return executeFolders("folder.arm",p);
    if (method == "midi.import" || method == "midi.export") return exchangeMidi(*this, method, p);
    if (method == "recovery.status" || method == "recovery.choose" || method == "autosave.set") return executeRecovery(method, p);
    if (method == "parameter.live") return executeLiveParameter(p);
    if (method == "session.get") return snapshot();
    if (method == "session.sync") return syncState(p.hasProperty("baseRevision") ? (int64)numberField(p, "baseRevision", -1, 9007199254740991.0) : -1);
    if (method == "audio.devices" || method == "audio.set" || method == "audio.test_tone" || method == "audio.control_panel")
        return executeAudioDevice(method, p);
    if (method == "jobs.get") return jobStatus(stringField(p, "jobId"));
    if (method == "render.stems") return startStemExport(p);
    if (method == "jobs.cancel") {
        const auto jobId = stringField(p, "jobId");
        if (isSampleJob(jobId)) return cancelSampleJob(jobId);
        return libraryJob(jobId) ? cancelLibraryScan(jobId) : cancelExport(jobId);
    }
    if (method.startsWith("library.")) return executeLibrary(method, p);
    if (method == "track.freeze" || method == "track.bounce") return startTrackRender(method, p);
    if (method == "plugins.scan" || method == "plugins.scan_folder" || method == "plugins.rescan"
        || method == "render.start" || method == "render.cue") return startJob(method, p);
    if (method == "audio.peaks") return audioPeaks(p);
    if (method.startsWith("sample.")) return executeSampleEditor(method, p);
    if (method == "audio.transients" || method == "audio.transient_preview" || method == "audio.transient_apply")
        return executeTransients(method, p);
    if (method.startsWith("warp.")) return executeWarp(method, p);
    if (method == "tempo.detect_curve" || method == "tempo.get_curve" || method == "tempo.set_curve"
        || method == "tempo.adapt_to_clip" || method == "tempo.conform_clip" || method.startsWith("tempo.settings"))
        return executeSmartTempo(method, p);
    if (method.startsWith("tempo.")) return executeTempo(method, p);
    if (method.startsWith("section.")) return executeArrangement(method, p);
    if (method.startsWith("chain.")) return executeChain(method, p);
    if (method.startsWith("scene.")) return executeScenes(method, p);
    if (method.startsWith("harmony.")) return executeHarmony(method, p);
    if (method.startsWith("groove.")) return executeGroove(method, p);
    if (method.startsWith("drum.pattern_")) return executeDrumPattern(method, p);
    if (method.startsWith("pattern.")) return executePattern(method, p);
    if (method.startsWith("sampler.")) return executeDrumRack(method, p);
    if (method.startsWith("multisample.")) return executeMultisampleCommand(*this, method, p);
    if (method.startsWith("granular.")) return executeGranularCommand(*this, method, p);
    if (method.startsWith("drum.")) return executeDrumRack(method, p);
    if (method.startsWith("marker.") || method.startsWith("timesig.")) return executeSongMap(method, p);
    if (method.startsWith("preset.")) return executePresets(method, p);
    if (method.startsWith("takes.")) return executeTakes(method, p);
    if (method.startsWith("midi_takes.")) return executeMidiTakes(method, p);
    if (method == "midi.recall_preview" || method == "midi.recall_apply") return executeMidiRecall(method, p);
    if (method.startsWith("track_versions.")) return executeTrackVersions(method, p);
    if (method.startsWith("macro.")) return executeTrackMacros(method, p);
    if (method.startsWith("modulator.")) return executeModulators(method, p);
    if (method.startsWith("rack.")) return executeParallelRacks(method, p);
    if (method.startsWith("articulation.")) return executeArticulations(method, p);
    if (method.startsWith("cue.") || method == "transport.metronome_target") return executeCueMix(method, p);
    if (method.startsWith("routing.")) return executeRouting(method, p);
    if (method.startsWith("monitor.")) return executeMonitor(method, p);
    if (method.startsWith("mixer.snapshot")) return executeMixerSnapshots(method, p);
    if (method.startsWith("range.")) return executeRange(method, p);
    if (method.startsWith("automation.") || method == "track.automation_mode") return executeAutomation(method, p);
    if (method == "track.input" || method == "track.arm" || method == "track.monitor" || method == "transport.record" || method == "transport.punch" || method.startsWith("recording.settings")
        || method == "transport.midi_cycle" || method == "transport.count_in")
    {
        auto result=executeRecording(method,p);
        if(method=="transport.record")updateSeparationPolicy();
        return result;
    }
    if (method == "plugin.state" || method == "plugin.state_set") return executePluginState(method, p);
    auto& transport = edit->getTransport();
    if (method == "transport.play" || method == "transport.stop" || method == "transport.toggle") {
        if (chainPlayback && method != "transport.play") { stopChainPlayback(); return true; }
        if (midiTakePreview && method != "transport.play") { stopMidiTakePreview(); return true; }
        stopTakePreview();
        const bool wasPlaying = transport.isPlaying();
        const bool play = method == "transport.play" || (method == "transport.toggle" && !wasPlaying);
        if (!play && countInActive()) { stopRecordingPass(); updateSeparationPolicy(); return true; }
        // A completed automation pass is the next undo action after stop.
        if (!play && automationModes && automationModes->finishPass()) {
            transport.stop(false, false);
            updateSeparationPolicy();
            captureNativeParameterState();
            return true;
        }
        if (!play && transport.isRecording()) { stopRecordingPass(); updateSeparationPolicy(); return true; }
        if (!play) {
            releaseEditChordPads(*edit);
            collectSceneCapture(true);
            returnSceneTracks();
        }
        clearPunchPostRoll();
        auto setPlaying = [this, &transport](bool enabled) {
            if (enabled) transport.play(false); else transport.stop(false, false);
            updateSeparationPolicy();
        };
        edit->getUndoManager().perform(new CallbackAction([this, setPlaying, play] {
            setPlaying(play);
            if (play && automationModes) automationModes->playbackStarted();
            if (!play) captureNativeParameterState();
        }, [this, setPlaying, wasPlaying] {
            setPlaying(wasPlaying);
            if (!wasPlaying) captureNativeParameterState();
        }));
        return true;
    }
    if (method == "transport.seek") {
        stopTakePreview();
        require(!transport.isRecording(), "Stop recording before moving the playhead");
        const auto before = transport.getPosition();
        const auto after = p.hasProperty("beat") ? beatTime(*edit, numberField(p, "beat", 0, 1000000))
            : te::TimePosition::fromSeconds(numberField(p, "seconds", 0, 86400));
        clearPunchPostRoll();
        edit->getUndoManager().perform(new CallbackAction([&transport, after] { transport.setPosition(after); }, [&transport, before] { transport.setPosition(before); }));
        return true;
    }
    if (method == "transport.loop") {
        require(!transport.isRecording(), "Stop recording before changing the loop");
        auto range = transport.getLoopRange();
        auto start = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0, 1000000) : timeBeat(*edit, range.getStart());
        auto end = p.hasProperty("endBeat") ? numberField(p, "endBeat", 0, 1000000) : timeBeat(*edit, range.getEnd());
        auto enabled = p.hasProperty("enabled") ? boolField(p, "enabled") : transport.looping.get();
        require(end >= start && (!enabled || end > start), "Loop end must be after loop start");
        if (enabled) clearPunchPostRoll();
        // Transport's cached values intentionally have no UndoManager in TE.
        transport.loopPoint1.setValue(beatTime(*edit, start), &edit->getUndoManager());
        transport.loopPoint2.setValue(beatTime(*edit, end), &edit->getUndoManager());
        transport.looping.setValue(enabled, &edit->getUndoManager());
        if (enabled && punchSettings().enabled) setPunch(object({{"enabled", false}}));
        return true;
    }
    if (method == "transport.metronome") {
        require(p.hasProperty("enabled") || p.hasProperty("accentBars") || p.hasProperty("target"),
            "Choose metronome, downbeat accent or target state");
        String target;
        if (p.hasProperty("target")) {
            target = stringField(p, "target");
            require(target == "main" || target == "cues" || target == "both",
                "Metronome target must be main, cues or both");
        }
        const bool nextEnabled = p.hasProperty("enabled") ? boolField(p, "enabled") : false;
        const bool nextAccent = p.hasProperty("accentBars") ? boolField(p, "accentBars") : false;
        auto* undo = &edit->getUndoManager();
        auto click = edit->state.getOrCreateChildWithName(te::IDs::CLICKTRACK, undo);
        if (p.hasProperty("enabled")) click.setProperty(te::IDs::active, nextEnabled, undo);
        if (p.hasProperty("accentBars")) click.setProperty(te::IDs::emphasiseBars, nextAccent, undo);
        if (p.hasProperty("target")) {
            click.setProperty("AFM_METRONOME_TARGET", target, undo);
            cueListen = syncCueMixRealtime(*edit, cueListen);
        }
        return true;
    }
    if (method == "track.view") {
        require(p.hasProperty("height"), "height must be an integer or null");
        const bool reset = p["height"].isVoid() || p["height"].isUndefined();
        const int height = reset ? 0 : integerField(p, "height", 24, 400);
        require(p.hasProperty("trackId") != p.hasProperty("trackIds"), "Supply trackId or trackIds");
        Array<te::AudioTrack*> targets;
        if (p.hasProperty("trackIds")) {
            const auto* ids = p["trackIds"].getArray();
            require(ids && !ids->isEmpty() && ids->size() <= 512, "trackIds must contain 1 to 512 track IDs");
            for (const auto& id : *ids) {
                require(id.isString() && id.toString().isNotEmpty(), "Invalid track ID");
                targets.addIfNotAlreadyThere(track(id.toString()));
            }
        } else targets.add(track(stringField(p, "trackId")));
        for (auto* target : targets) {
            if (reset) target->state.removeProperty("AFM_TRACK_HEIGHT", nullptr);
            else target->state.setProperty("AFM_TRACK_HEIGHT", height, nullptr);
        }
        return object({{"height", reset ? var() : var(height)}, {"updated", targets.size()}});
    }
    if (method == "track.add") {
        auto name = stringField(p, "name").substring(0, 128);
        auto tracks = te::getAudioTracks(*edit);
        require(tracks.size() < 512, "Track limit reached");
        auto kind = p.hasProperty("kind") ? stringField(p, "kind") : "audio";
        const bool mixerTrack = kind == "group" || kind == "return";
        require(kind == "audio" || kind == "instrument" || mixerTrack, "Unknown track kind");
        require(!mixerTrack || !transport.isRecording(), "Stop recording before changing routing");
        const int bus = kind == "return" ? nextReturnBus(*edit) : -1;
        int index = p.hasProperty("index") ? integerField(p, "index", 0, tracks.size()) : tracks.size();
        auto colour = p.hasProperty("color") ? colourField(p) : Colour(0xff7c9cbf);
        bool instrument = !p.hasProperty("instrument") || boolField(p, "instrument");
        edit->ensureNumberOfAudioTracks(tracks.size() + 1);
        auto* t = te::getAudioTracks(*edit).getLast();
        t->setName(name); t->setColour(colour);
        t->state.setProperty("AFM_KIND", kind, &edit->getUndoManager());
        if (kind == "instrument") t->state.setProperty("AFM_INPUT", allMidiInputId, &edit->getUndoManager());
        t->state.setProperty(outputRouteProperty, "master", &edit->getUndoManager());
        t->getVolumePlugin()->setVolumeDb(mixerTrack ? 0.0f : -12.0f);
        if (bus >= 0) addReturnInput(*t, bus);
        for (auto* plugin : t->pluginList) seedParameterState(*plugin);
        if (index < tracks.size()) {
            edit->moveTrack(t, te::TrackInsertPoint(*tracks[index], true));
            syncTrackOutputs(*edit);
        }
        if (kind == "instrument" && instrument) {
            auto synth = edit->getPluginCache().createNewPlugin(te::FourOscPlugin::xmlTypeName, {});
            require(synth != nullptr, "Cannot create 4OSC");
            t->pluginList.insertPlugin(synth, 0, nullptr);
            seedParameterState(*synth);
        }
        return object({{"trackId", t->itemID.toString()}});
    }
    if (method == "note.preview") {
        // Live audition through the track's instrument (piano-roll keys, note drawing).
        // Uses Tracktion guide notes: not part of the edit, no undo, no revision.
        auto* target = track(stringField(p, "trackId"));
        require(p["on"].isBool(), "on must be true or false");
        const auto channel = te::MidiChannel(p.hasProperty("channel") ? integerField(p, "channel", 1, 16) : 1);
        if (!(bool)p["on"]) {
            ++notePreviewGeneration;
            target->turnOffGuideNotes();
            return object({{"played", false}});
        }
        if (isMixerTrack(*target) || !isInstrumentTrack(*target) || isFrozenTrack(*target))
            return object({{"played", false}, {"reason", isFrozenTrack(*target) ? "frozen" : "no-instrument"}});
        const int pitch = integerField(p, "pitch", 0, 127);
        const int velocity = p.hasProperty("velocity") ? integerField(p, "velocity", 1, 127) : 100;
        auto& transport = edit->getTransport();
        const bool fresh = !transport.isPlayContextActive();
        transport.ensureContextAllocated();
        if (fresh) {
            // The first note after loading would reach a graph that is still being built
            // and be lost; give the new playback graph a moment, then play it.
            const auto id = target->itemID.toString();
            const auto* forEdit = edit.get();
            const int generation = notePreviewGeneration;
            Timer::callAfterDelay(250, [this, id, forEdit, generation, pitch, channel, velocity] {
                if (edit.get() != forEdit || generation != notePreviewGeneration) return;
                try { track(id)->playGuideNote(pitch, channel, velocity, true, true, false); } catch (const std::exception&) {}
            });
            return object({{"played", true}, {"pitch", pitch}, {"delayedMs", 250}});
        }
        // Monophonic audition: releasing the previous key first keeps glissandos clean.
        target->playGuideNote(pitch, channel, velocity, true, true, false);
        return object({{"played", true}, {"pitch", pitch}});
    }
    if (method == "track.polarity") {
        auto id = stringField(p, "trackId");
        auto* volume = id == "master" ? edit->getMasterVolumePlugin().get() : track(id)->getVolumePlugin();
        require(volume != nullptr, "Volume plugin unavailable");
        const bool inverted = boolField(p, "inverted");
        beginParameterEdit(*edit, {}, volume);
        volume->polarity.setValue(inverted, &edit->getUndoManager());
        return object({{"trackId", id}, {"polarityInverted", volume->polarity.get()}});
    }
    if (method == "track.gain" || method == "track.pan") {
        auto id = stringField(p, "trackId");
        auto* volume = id == "master" ? edit->getMasterVolumePlugin().get() : track(id)->getVolumePlugin();
        require(volume != nullptr, "Volume plugin unavailable");
        if (method == "track.gain") {
            const auto db = (float)numberField(p, "db", -100, 12);
            beginParameterEdit(*edit, {}, volume);
            volume->setVolumeDb(db);
            volume->state.setProperty("AFM_STATIC_VOLUME", volume->volParam->getCurrentExplicitValue(), &edit->getUndoManager());
        } else {
            const auto pan = (float)numberField(p, "pan", -1, 1);
            beginParameterEdit(*edit, {}, volume);
            volume->setPan(pan);
            volume->state.setProperty("AFM_STATIC_PAN", volume->panParam->getCurrentExplicitValue(), &edit->getUndoManager());
        }
        return true;
    }
    if (method == "track.color_batch") {
        require(!transport.isRecording(), "Stop recording before recoloring tracks");
        const auto* changes = p["tracks"].getArray();
        require(changes && !changes->isEmpty() && changes->size() <= 128, "Supply 1 to 128 track colors");
        std::vector<std::pair<te::AudioTrack*, Colour>> colors;
        std::set<te::AudioTrack*> seen;
        for (const auto& item : *changes) {
            auto* target = track(stringField(item, "trackId"));
            require(seen.insert(target).second, "Track color batch contains a duplicate track");
            colors.emplace_back(target, colourField(item));
        }
        int changed = 0;
        for (const auto& [target, color] : colors) {
            if (target->getColour() == color) continue;
            setFolderColour(*target,color);
            ++changed;
        }
        return object({{"changed", changed}});
    }
    if (method == "track.delay" || method == "track.solo_safe") return executeChannelStrip(method, p);
    if (method.startsWith("eq.match_")) return executeMatchEq(method, p);
    if (method.startsWith("track.")) {
        auto* t = track(stringField(p, "trackId"));
        if (method == "track.unfreeze") return unfreezeTrack(*t);
        if (method == "track.duplicate") {
            require(!frozenSource(*t).hasProperty(freezeGroupProperty), "Unfreeze the shared instrument before changing its tracks");
            if (isFolderTrack(*t)) return executeFolders("folder.duplicate",p);
            require(te::getAudioTracks(*edit).size() < 512, "Project track limit reached");
            require(!isMixerTrack(*t) || !transport.isRecording(), "Stop recording before changing routing");
            const int bus = isReturnTrack(*t) ? nextReturnBus(*edit) : -1;
            captureNativeParameterState(true);
            auto copy = edit->copyTrack(t, te::TrackInsertPoint(*t, false));
            auto* duplicate = dynamic_cast<te::AudioTrack*>(copy.get());
            require(duplicate != nullptr, "Could not duplicate track");
            duplicate->setName(t->getName() + " 2");
            unlinkDuplicatedTrackVersions(*duplicate);
            unlinkDuplicatedTrackPatterns(*duplicate);
            if (bus >= 0) {
                auto* receiver = duplicate->pluginList.findFirstPluginOfType<te::AuxReturnPlugin>();
                require(receiver != nullptr, "Return track has no return input");
                receiver->busNumber = bus;
            }
            duplicateInstrumentRacks(*t, *duplicate);
            duplicateParallelRacks(*t, *duplicate);
            syncTrackOutputs(*edit);
            for (auto* device : soundDevices(*duplicate)) queueNativeParameterRestore(*device);
            // Persist a disconnected assignment too; duplicating saved music
            // must not depend on the original input hardware being connected.
            auto input = duplicate->state["AFM_INPUT"].toString();
            for (auto* device : availableInputs()) if (device->getDeviceID() == input) { assignInput(*duplicate, input); break; }
            return object({{"trackId", duplicate->itemID.toString()}});
        }
        if (method == "track.delete") {
            require(!frozenSource(*t).hasProperty(freezeGroupProperty), "Unfreeze the shared instrument before changing its tracks");
            if (isVcaTrack(*t)) return executeVca("vca.delete", object({{"vcaId", t->itemID.toString()}}));
            require(!isFolderTrack(*t), String::fromUTF8("请通过文件夹删除菜单选择保留轨道或一同删除"));
            require(!isMixerTrack(*t) || !transport.isRecording(), "Stop recording before changing routing");
            require(!transport.isRecording() || !(bool)t->state["AFM_ARMED"], "Stop recording before deleting an armed track");
            for (auto* slot : userPlugins(t->pluginList))
                if (auto* primary = managedInstrumentRack(*slot)) {
                    require(!transport.isRecording(), "Stop recording before changing routing");
                    removeInstrumentRack(*primary);
                }
            releaseTrackChordPads(*t, true);
            removeTrackParallelRacks(*t);
            removeVcaReferences(*t);
            removeTrackRoutes(*t);
            removeTrackFromPatterns(*edit, *t);
            edit->deleteTrack(t);
            syncTrackOutputs(*edit);
            return true;
        }
        if (method == "track.rename") { t->setName(stringField(p, "name").substring(0, 128)); return true; }
        if (method == "track.color") { setFolderColour(*t,colourField(p)); return true; }
        if (method == "track.move") {
            if (isFolderTrack(*t)) return executeFolders("folder.move",p);
            auto tracks = te::getAudioTracks(*edit);
            auto index = integerField(p, "index", 0, tracks.size() - 1);
            tracks.removeFirstMatchingValue(t);
            if (tracks.isEmpty()) return true;
            // Anchor the first slot to a real sibling so the audio track stays
            // after the global edit tracks and the engine won't reorder it later.
            auto destination = index == 0 ? te::TrackInsertPoint(*tracks.getFirst(), true)
                : te::TrackInsertPoint(nullptr, tracks[index - 1]);
            edit->moveTrack(t, destination);
            syncTrackOutputs(*edit);
            return true;
        }
        if (method == "track.enable") {
            require(!isVcaTrack(*t), "VCA tracks cannot be disabled");
            require(!transport.isRecording(), "Stop recording before enabling or disabling tracks");
            const bool enabled = boolField(p, "enabled");
            if (builtinContinuity) builtinContinuity->arm();
            t->setProcessing(enabled);
            return object({{"trackId", t->itemID.toString()}, {"enabled", t->isProcessing(false)}});
        }
        if (method == "track.mute") { setFolderMuteSolo(*t,boolField(p, "enabled"),false); return true; }
        if (method == "track.solo") {
            const bool enabled = boolField(p, "enabled");
            require(!enabled || !isReturnTrack(*t), "Solo the source tracks to hear their returns");
            setFolderMuteSolo(*t,enabled,true);
            return true;
        }
    }
    if (handlesAudioClipEdit(method)) return executeAudioClipEdit(*this, method, p);
    if (method.startsWith("midi.") || method.startsWith("clip.") || method == "audio.import") return executeClips(method, p);
    if (method.startsWith("plugin.") || method.startsWith("plugins.")) return executePlugins(method, p);
    if (method == "edit.history") {
        constexpr int limit = 100;
        const auto& manager = edit->getUndoManager();
        auto entries = [&](const StringArray& names, bool undoing) {
            Array<var> result;
            for (int i = 0; i < jmin(limit, names.size()); ++i) {
                const auto at = manager.getLastActionTimeForTransaction(undoing ? -1 - i : i);
                result.add(object({{"index", i}, {"label", names[i]}, {"at", at.toMilliseconds()}}));
            }
            return result;
        };
        return object({{"undo", entries(manager.getUndoDescriptions(), true)},
            {"redo", entries(manager.getRedoDescriptions(), false)}, {"limit", limit}});
    }
    if (method == "edit.undo" || method == "edit.redo") {
        const int requested = p.hasProperty("steps") ? integerField(p, "steps", 1, 100) : 1;
        stopTakePreview();
        finishRecording();
        releaseEditChordPads(*edit);
        auto& manager = edit->getUndoManager();
        const bool undoing = method == "edit.undo";
        int steps = 0;
        while (steps < requested && (undoing ? manager.canUndo() : manager.canRedo())) {
            if (undoing) edit->undo(); else edit->redo();
            // JUCE clears the history if an action could not be applied.
            if (!(undoing ? manager.canRedo() : manager.canUndo())) break;
            ++steps;
        }
        refreshAraClips(*edit);
        syncTrackOutputs(*edit);
        cueListen = syncCueMixRealtime(*edit, cueListen);
        edit->tempoSequence.updateTempoData();
        return steps;
    }
    throw std::runtime_error("Unknown method: " + method.toStdString());
}
}
