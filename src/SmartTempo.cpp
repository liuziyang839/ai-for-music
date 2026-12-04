#include "SmartTempo.h"
#include "SmartTempoDSP.h"
#include "Timeline.h"
#include "Warp.h"
#include "Harmony.h"

namespace afm {
using namespace juce;
namespace {
const Identifier curveType("AFM_SMART_TEMPO");
constexpr auto automaticSetting = "AFM_SMART_TEMPO_AUTO";

String canonicalReal(double value) {
    if (!std::isfinite(value) || std::abs(value) < 1e-12) return "0";
    for (int i = 0; i < 2; ++i) value = var(value).toString().getDoubleValue();
    return var(value).toString();
}

String sourceSignature(const te::Clip& clip) {
    const auto pos = clip.getPosition();
    auto description = object({
        {"id", clip.itemID.toString()},
        {"start", canonicalReal(pos.getStart().inSeconds())},
        {"length", canonicalReal(pos.getLength().inSeconds())},
        {"offset", canonicalReal(pos.offset.inSeconds())},
        {"sync", (int)clip.getSyncType()},
        {"takes", takeStack(clip).isValid()}
    });
    auto* fields = description.getDynamicObject();
    if (const auto* midi = dynamic_cast<const te::MidiClip*>(&clip)) {
        const auto& quant = midi->getQuantisation();
        const auto groove = midi->getGrooveTemplate();
        fields->setProperty("kind", "midi");
        fields->setProperty("channel", jmax(1, midi->getMidiChannel().getChannelNumber()));
        fields->setProperty("looped", midi->isLooping());
        fields->setProperty("loopStart", midi->isLooping() ? canonicalReal(midi->getLoopStartBeats().inBeats()) : String("0"));
        fields->setProperty("loopLength", midi->isLooping() ? canonicalReal(midi->getLoopLengthBeats().inBeats()) : String("0"));
        fields->setProperty("quantType", quant.isEnabled() ? quant.getType(false) : String());
        fields->setProperty("quantProportion", quant.isEnabled() ? canonicalReal(quant.getProportion()) : String("0"));
        fields->setProperty("groove", groove);
        fields->setProperty("grooveStrength", groove.isNotEmpty() ? canonicalReal(midi->getGrooveStrength()) : String("0"));
        fields->setProperty("midiTakes", midi->hasAnyTakes());
        Array<var> notes, controllers, sysex, tempos, meters;
        const auto& sequence = midi->getSequence();
        for (const auto* note : sequence.getNotes())
            notes.add(Array<var>{note->getNoteNumber(), canonicalReal(note->getStartBeat().inBeats()),
                canonicalReal(note->getLengthBeats().inBeats()), note->getVelocity(), note->isMute()});
        for (const auto* event : sequence.getControllerEvents())
            controllers.add(Array<var>{canonicalReal(event->getBeatPosition().inBeats()),
                event->getType(), event->getControllerValue()});
        for (const auto* event : sequence.getSysexEvents()) {
            const auto& msg = event->getMessage();
            sysex.add(Array<var>{canonicalReal(event->getBeatPosition().inBeats()),
                String::toHexString(msg.getRawData(), msg.getRawDataSize(), 0)});
        }
        for (const auto& point : readTempoPoints(clip.edit.tempoSequence))
            tempos.add(Array<var>{canonicalReal(point.beat), canonicalReal(point.bpm),
                canonicalReal(point.curve), point.endBpm ? var(canonicalReal(*point.endBpm)) : var()});
        for (const auto& meter : readMeterPoints(clip.edit.tempoSequence))
            meters.add(Array<var>{canonicalReal(meter.beat), meter.numerator, meter.denominator, meter.triplets});
        fields->setProperty("notes", notes);
        fields->setProperty("controllers", controllers);
        fields->setProperty("sysex", sysex);
        fields->setProperty("tempos", tempos);
        fields->setProperty("meters", meters);
    } else {
        const auto file = clip.getCurrentSourceFile();
        fields->setProperty("kind", "audio");
        fields->setProperty("file", file.getFullPathName());
        fields->setProperty("size", file.getSize());
        fields->setProperty("modified", file.getLastModificationTime().toMilliseconds());
        fields->setProperty("speed", canonicalReal(clip.getSpeedRatio()));
        if (const auto* wave = dynamic_cast<const te::WaveAudioClip*>(&clip)) {
            fields->setProperty("reversed", wave->getIsReversed());
            fields->setProperty("looped", wave->isLooping());
            fields->setProperty("autoTempo", wave->getAutoTempo());
            fields->setProperty("autoPitch", wave->getAutoPitch());
            fields->setProperty("warpTime", wave->getWarpTime());
            fields->setProperty("pitchChange", canonicalReal(wave->getPitchChange()));
            fields->setProperty("transpose", wave->getTransposeSemiTones(false));
            fields->setProperty("ara", wave->isUsingARA());
            fields->setProperty("anyTakes", wave->hasAnyTakes());
        }
        Array<var> warp;
        for (const auto& anchor : readWarp(warpState(clip)))
            warp.add(Array<var>{canonicalReal(anchor.sourceSeconds), canonicalReal(anchor.targetBeat)});
        fields->setProperty("warp", warp);
    }
    return JSON::toString(description, true);
}

void checkSource(te::Clip& clip) {
    if (auto* midi = dynamic_cast<te::MidiClip*>(&clip)) {
        require(!takeStack(clip).isValid(), "Choose an individual MIDI performance");
        require(midi->getSequenceLooped().getNumNotes() <= 10000, "Smart Tempo supports up to 10000 MIDI notes");
        requireEditableClips(*midi->getAudioTrack());
    } else {
        const auto reason = warpEligibility(clip);
        require(reason.isEmpty() && !warpState(clip).isValid(), "Bounce existing time/pitch processing or take comps before Smart Tempo: " + reason);
    }
    require(clip.getPosition().getLength().inSeconds() > .1 && clip.getPosition().getLength().inSeconds() <= 600,
        "Smart Tempo needs a performance of 0.1 to 600 seconds");
}

var checkedCurve(var result, const var& params, double duration) {
    require(result.isObject(), "Analyze this clip before applying Smart Tempo");
    result = result.clone();
    if (params.hasProperty("beats")) result.getDynamicObject()->setProperty("beats", params["beats"]);
    const auto* beats = result["beats"].getArray();
    require(beats && beats->size() >= 4 && beats->size() <= 4096, "Use 4 to 4096 beat points");
    const int count = integerField(result, "beatsPerBar", 1, 32);
    const double unit = numberField(result, "beatUnit", .25, 4);
    const int downbeat = params.hasProperty("downbeatIndex") ? integerField(params, "downbeatIndex", 0, count - 1)
        : integerField(result, "downbeatIndex", 0, count - 1);
    Array<var> rows;
    double previous = -1;
    for (int i = 0; i < beats->size(); ++i) {
        const double seconds = numberField((*beats)[i], "seconds", 0, duration);
        if (i > 0) {
            const double bpm = 60 * unit / (seconds - previous);
            require(seconds > previous && bpm >= te::TempoSetting::minBPM && bpm <= te::TempoSetting::maxBPM,
                "Beat points must advance at 20 to 300 BPM");
        }
        const double confidence = (*beats)[i].hasProperty("confidence") ? numberField((*beats)[i], "confidence", 0, 1) : 1.;
        rows.add(object({{"seconds", seconds}, {"confidence", confidence},
            {"downbeat", i % count == downbeat}}));
        previous = seconds;
    }
    result.getDynamicObject()->setProperty("beats", rows);
    result.getDynamicObject()->setProperty("downbeatIndex", downbeat);
    return result;
}

void storeCurve(te::Clip& clip, const var& result) {
    auto* undo = &clip.edit.getUndoManager();
    auto previous = clip.state.getChildWithName(curveType);
    if (previous.isValid()) clip.state.removeChild(previous, undo);
    auto state = te::createValueTree(curveType, "curve", JSON::toString(result, true),
        "signature", sourceSignature(clip), "version", Uuid().toString());
    clip.state.appendChild(state, undo);
}

te::TimePosition midiNoteTime(const te::MidiClip& clip, const te::MidiNote& note, bool end = false) {
    auto time = end ? note.getEditEndTime(clip) : note.getEditStartTime(clip);
    const auto* groove = clip.edit.engine.getGrooveTemplateManager().getTemplateByName(clip.getGrooveTemplate());
    if (groove && !groove->isEmpty()) time = groove->editTimeToGroovyTime(time, clip.getGrooveStrength(), clip.edit);
    return time;
}

struct MidiTimes {
    te::MidiClip* clip;
    te::ClipPosition position;
    struct Note { te::MidiNote* note; double start, end; };
    struct Controller { te::MidiControllerEvent* event; double seconds; };
    struct Sysex { te::MidiSysexEvent* event; double seconds; };
    std::vector<Note> notes;
    std::vector<Controller> controllers;
    std::vector<Sysex> sysex;

    explicit MidiTimes(te::MidiClip& source) : clip(&source), position(source.getPosition()) {
        if (source.isLooping()) {
            auto expanded = source.getSequenceLooped().state.createCopy();
            source.setLoopRangeBeats({});
            te::MidiList sequence(expanded, nullptr);
            source.getSequence().copyFrom(sequence, &source.edit.getUndoManager());
            source.setPosition(position);
        }
        for (auto* note : source.getSequence().getNotes())
            notes.push_back({note, midiNoteTime(source, *note).inSeconds(), midiNoteTime(source, *note, true).inSeconds()});
        for (auto* event : source.getSequence().getControllerEvents())
            controllers.push_back({event, event->getEditTime(source).inSeconds()});
        for (auto* event : source.getSequence().getSysexEvents())
            sysex.push_back({event, event->getEditTime(source).inSeconds()});
        if (source.getQuantisation().isEnabled()) source.setQuantisation(te::QuantisationType());
        if (source.getGrooveTemplate().isNotEmpty()) source.setGrooveTemplate({});
    }

    void restore(const std::function<double(double)>& beatAt, bool restorePosition) {
        if (restorePosition) clip->setPosition(position);
        double origin = clip->getContentStartBeat().inBeats();
        for (const auto& note : notes) origin = std::min(origin, beatAt(note.start));
        for (const auto& row : controllers) origin = std::min(origin, beatAt(row.seconds));
        for (const auto& row : sysex) origin = std::min(origin, beatAt(row.seconds));
        if (origin < clip->getContentStartBeat().inBeats() - 1e-9)
            clip->setOffset(clip->getPosition().getStart() - beatTime(clip->edit, origin));
        auto* undo = &clip->edit.getUndoManager();
        for (const auto& note : notes) {
            const auto start = beatAt(note.start) - origin;
            note.note->setStartAndLength(te::BeatPosition::fromBeats(start),
                te::BeatDuration::fromBeats(std::max(1e-9, beatAt(note.end) - beatAt(note.start))), undo);
        }
        for (const auto& row : controllers)
            row.event->setBeatPosition(te::BeatPosition::fromBeats(beatAt(row.seconds) - origin), undo);
        for (const auto& row : sysex)
            row.event->setBeatPosition(te::BeatPosition::fromBeats(beatAt(row.seconds) - origin), undo);
    }
};

struct AbsoluteWarp {
    te::WaveAudioClip* clip;
    te::ClipPosition position;
    WarpMap anchors;
    double origin, sourceStart;

    explicit AbsoluteWarp(te::WaveAudioClip& source) : clip(&source), position(source.getPosition()),
        anchors(readWarp(warpState(source))), origin(source.getStartBeat().inBeats() - source.getOffsetInBeats().inBeats()),
        sourceStart(warpSourceAtBeat(anchors, source.getOffsetInBeats().inBeats())) {}

    void restore(const te::tempo::Sequence& before, const te::tempo::Sequence& after,
                 const std::vector<TempoPoint>& oldPoints, const std::vector<TempoPoint>& newPoints) {
        const auto atSource = [&](double source) {
            return before.toTime(te::BeatPosition::fromBeats(origin + warpBeatAtSource(anchors, source)));
        };
        const auto first = atSource(0), last = atSource(anchors.back().sourceSeconds);
        const double nextOrigin = after.toBeats(first).inBeats();
        std::vector<double> sources;
        for (const auto& anchor : anchors) sources.push_back(anchor.sourceSeconds);
        const auto addBoundary = [&](te::TimePosition time) {
            if (time > first && time < last)
                sources.push_back(warpSourceAtBeat(anchors, before.toBeats(time).inBeats() - origin));
        };
        for (const auto& point : oldPoints) addBoundary(before.toTime(te::BeatPosition::fromBeats(point.beat)));
        for (const auto& point : newPoints) addBoundary(after.toTime(te::BeatPosition::fromBeats(point.beat)));
        std::sort(sources.begin(), sources.end());
        sources.erase(std::unique(sources.begin(), sources.end(), [](double a, double b) { return std::abs(a - b) < 1e-8; }), sources.end());
        auto state = warpState(*clip);
        auto replacement = state.createCopy();
        replacement.removeAllChildren(nullptr);
        WarpMap mapped;
        for (double source : sources) {
            const double beat = after.toBeats(atSource(source)).inBeats() - nextOrigin;
            mapped.push_back({source, beat});
            replacement.appendChild(te::createValueTree(te::IDs::AFM_WARP_ANCHOR,
                te::IDs::sourceTime, source, te::IDs::startBeat, beat), nullptr);
        }
        replacement.setProperty("version", Uuid().toString(), nullptr);
        clip->state.removeChild(state, clip->getUndoManager());
        clip->state.appendChild(replacement, clip->getUndoManager());
        clip->setPosition({position.time, warpOffsetAt(clip->edit, position.getStart(), warpBeatAtSource(mapped, sourceStart))});
    }
};
}

var smartTempoSummary(const te::Clip& clip) {
    const auto state = clip.state.getChildWithName(curveType);
    if (!state.isValid()) return {};
    if (state["signature"].toString() != sourceSignature(clip)) return {};
    auto result = JSON::parse(state["curve"].toString());
    if (!result.isObject() || !result["beats"].isArray()) return {};
    result.getDynamicObject()->setProperty("version", state["version"]);
    return result;
}

var Session::executeSmartTempo(const String& method, const var& p) {
    auto& properties = engine.getPropertyStorage().getPropertiesFile();
    if (method == "tempo.settings" || method == "tempo.settings_set") {
        if (method == "tempo.settings_set") {
            properties.setValue(automaticSetting, boolField(p, "autoAnalyzeRecording"));
            properties.saveIfNeeded();
        }
        return object({{"autoAnalyzeRecording", properties.getBoolValue(automaticSetting, false)}});
    }
    auto* source = clip(stringField(p, "clipId"));
    if (method == "tempo.detect_curve") {
        checkSource(*source);
        require(!edit->getTransport().isRecording(), "Stop recording before analyzing Smart Tempo");
        for (auto& existing : jobs) {
            updateJob(*existing);
            require(existing->collected, "Another scan, render or analysis is still running");
        }
        auto job = std::make_unique<Job>();
        job->id = Uuid().toString();
        job->kind = "analysis";
        job->analysis = std::make_unique<AnalysisJob>();
        auto& data = *job->analysis;
        data.method = method;
        data.clipId = source->itemID.toString();
        data.projectState = edit->state;
        data.sourceInfo = sourceSignature(*source);
        const auto position = source->getPosition();
        data.start = position.getStart().inSeconds();
        const auto& meter = edit->tempoSequence.getTimeSigAt(position.getStart());
        const int beatsPerBar = p.hasProperty("beatsPerBar") ? integerField(p, "beatsPerBar", 1, 32) : meter.numerator.get();
        const double unit = 4. / meter.denominator.get();
        auto config = object({{"method", method}, {"beatsPerBar", beatsPerBar}, {"beatUnit", unit},
            {"duration", position.getLength().inSeconds()}});
        if (auto* midi = dynamic_cast<te::MidiClip*>(source)) {
            std::map<double, double> attacks;
            for (const auto* note : midi->getSequenceLooped().getNotes()) {
                if (note->isMute()) continue;
                const auto seconds = midiNoteTime(*midi, *note).inSeconds() - data.start;
                if (seconds >= 0 && seconds < position.getLength().inSeconds())
                    attacks[seconds] += std::pow(note->getVelocity() / 127., 2);
            }
            Array<var> onsets;
            for (const auto& [seconds, strength] : attacks)
                onsets.add(object({{"seconds", seconds}, {"strength", std::sqrt(strength)}, {"bass", 0.}}));
            require(onsets.size() >= 4, "Smart Tempo needs at least four distinct MIDI attacks");
            config.getDynamicObject()->setProperty("onsets", onsets);
        } else {
            data.source = source->getCurrentSourceFile();
            data.first = position.offset.inSeconds();
            data.end = data.first + position.getLength().inSeconds();
            data.size = data.source.getSize();
            data.modified = data.source.getLastModificationTime().toMilliseconds();
            config.getDynamicObject()->setProperty("path", data.source.getFullPathName());
            config.getDynamicObject()->setProperty("firstSeconds", data.first);
            config.getDynamicObject()->setProperty("endSeconds", data.end);
        }
        const auto directory = root.getChildFile(".runtime/analysis").getChildFile(job->id);
        require(directory.createDirectory().wasOk(), "Cannot create Smart Tempo workspace");
        data.configFile = directory.getChildFile("config.json");
        data.progressFile = directory.getChildFile("progress.json");
        data.cancelFile = directory.getChildFile("cancel");
        job->resultFile = directory.getChildFile("result.json");
        config.getDynamicObject()->setProperty("progressFile", data.progressFile.getFullPathName());
        config.getDynamicObject()->setProperty("cancelFile", data.cancelFile.getFullPathName());
        require(data.configFile.replaceWithText(JSON::toString(config)), "Cannot write Smart Tempo request");
        data.worker = std::make_unique<ChildProcess>();
        require(data.worker->start(StringArray{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
            "--analysis-worker", data.configFile.getFullPathName(), job->resultFile.getFullPathName()}, 0), "Cannot start Smart Tempo worker");
        const auto id = job->id;
        if (jobs.size() >= 10) jobs.erase(jobs.begin());
        jobs.push_back(std::move(job));
        return object({{"jobId", id}});
    }

    var curve;
    if (p.hasProperty("jobId")) {
        Job* found = nullptr;
        for (auto& job : jobs) if (job->id == stringField(p, "jobId")) found = job.get();
        require(found && found->analysis && found->analysis->method == "tempo.detect_curve", "Smart Tempo job not found");
        updateJob(*found);
        const auto& data = *found->analysis;
        require(found->collected && (bool)found->result["ok"], "Smart Tempo analysis has no completed result");
        require(data.projectState == edit->state && data.clipId == source->itemID.toString(), "Analysis belongs to another clip or project session");
        require(data.sourceInfo.toString() == sourceSignature(*source), "Analyzed clip changed; analyze again");
        curve = found->result;
    } else {
        const auto state = source->state.getChildWithName(curveType);
        if (state.isValid()) {
            require(state["signature"].toString() == sourceSignature(*source), "Analyzed clip changed; analyze again");
            curve = JSON::parse(state["curve"].toString());
        }
    }
    if (curve.isObject()) curve = checkedCurve(curve, p, source->getPosition().getLength().inSeconds());
    if (method == "tempo.get_curve") {
        Array<var> affected;
        for (const auto* track : te::getAudioTracks(*edit)) for (const auto* other : track->getClips())
            if (other != source) affected.add(object({{"clipId", other->itemID.toString()}, {"name", other->getName()},
                {"trackName", track->getName()}, {"startSeconds", other->getPosition().getStart().inSeconds()},
                {"startBeat", other->getStartBeat().inBeats()}}));
        return object({{"clipId", source->itemID.toString()}, {"curve", curve}, {"affectedClips", affected},
            {"duration", source->getPosition().getLength().inSeconds()}, {"expectedRevision", revision}});
    }
    require(method == "tempo.set_curve" || method == "tempo.adapt_to_clip" || method == "tempo.conform_clip", "Unknown Smart Tempo command");
    require(!edit->getTransport().isRecording(), "Stop recording before applying Smart Tempo");
    checkSource(*source);
    require(curve.isObject(), "Analyze this clip before applying Smart Tempo");
    if (method == "tempo.set_curve") {
        storeCurve(*source, curve);
        return curve;
    }

    const auto& beats = *curve["beats"].getArray();
    const double unit = curve["beatUnit"];
    const int downbeat = curve["downbeatIndex"], beatsPerBar = curve["beatsPerBar"];
    const double start = source->getPosition().getStart().inSeconds();
    const auto previousPoints = readTempoPoints(edit->tempoSequence);
    const auto meters = readMeterPoints(edit->tempoSequence);
    const auto before = makeTempoSequence(previousPoints, meters);
    const double firstSeconds = beats[0]["seconds"];

    if (method == "tempo.conform_clip") {
        const double current = source->getStartBeat().inBeats();
        const double firstTarget = p.hasProperty("targetBeat") ? numberField(p, "targetBeat", 0, 1000000)
            : std::ceil((current + firstSeconds * edit->tempoSequence.getBeatsPerSecondAt(source->getPosition().getStart())) / unit - 1e-8) * unit;
        WarpMap local;
        for (int i = 0; i < beats.size(); ++i) local.push_back({(double)beats[i]["seconds"], firstTarget + i * unit});
        const auto mappedBeat = [&](double seconds) { return warpBeatAtSource(local, seconds - start); };
        if (auto* midi = dynamic_cast<te::MidiClip*>(source)) {
            MidiTimes times(*midi);
            const auto pos = midi->getPosition();
            const auto begin = beatTime(*edit, mappedBeat(start));
            const auto end = beatTime(*edit, mappedBeat(pos.getEnd().inSeconds()));
            require(begin >= te::TimePosition() && end < te::Edit::getMaximumEditEnd(), "Conforming would exceed project time limits");
            midi->setPosition({{begin, end}, pos.offset});
            times.restore(mappedBeat, false);
        } else {
            auto& wave = *static_cast<te::WaveAudioClip*>(source);
            const auto info = te::AudioFile(engine, wave.getCurrentSourceFile()).getInfo();
            const auto offset = wave.getPosition().offset.inSeconds();
            const double targetOrigin = firstTarget - unit * firstSeconds / ((double)beats[1]["seconds"] - firstSeconds);
            const double sourceOrigin = offset;
            const auto absoluteTarget = [&](double seconds) { return warpBeatAtSource(local, seconds - sourceOrigin); };
            const double fileOriginBeat = absoluteTarget(0);
            require(targetOrigin >= 0, "Move the clip later before conforming a pickup");
            Array<var> anchors;
            anchors.add(object({{"sourceSeconds", 0.}, {"targetBeat", 0.}}));
            for (const auto& beat : local) {
                const double seconds = sourceOrigin + beat.sourceSeconds;
                if (seconds > 1e-8 && seconds < info.getLengthInSeconds() - 1e-8)
                    anchors.add(object({{"sourceSeconds", seconds}, {"targetBeat", beat.targetBeat - fileOriginBeat}}));
            }
            anchors.add(object({{"sourceSeconds", info.getLengthInSeconds()},
                {"targetBeat", absoluteTarget(info.getLengthInSeconds()) - fileOriginBeat}}));
            // Validate before enabling so errors leave the transaction unchanged.
            WarpAnchor previous{0, 0};
            for (int i = 1; i < anchors.size(); ++i) {
                const WarpAnchor next{(double)anchors[i]["sourceSeconds"], (double)anchors[i]["targetBeat"]};
                require(warpSegmentFits(previous, next, info.sampleRate), "Conform anchors exceed supported Warp rates");
                previous = next;
            }
            executeWarp("warp.enable", object({{"clipId", source->itemID.toString()}}));
            executeWarp("warp.set", object({{"clipId", source->itemID.toString()}, {"anchors", anchors}}));
            const auto begin = beatTime(*edit, targetOrigin);
            // warp.set has changed the physical length. Use the original analyzed duration for the audible window.
            const auto visibleEnd = beatTime(*edit, absoluteTarget(offset + (double)curve["audioSeconds"]));
            wave.setPosition({{begin, visibleEnd}, warpOffsetAt(*edit, begin, targetOrigin - fileOriginBeat)});
        }
        // The original performance curve remains available through undo.
        return object({{"clipId", source->itemID.toString()}, {"firstTargetBeat", firstTarget}, {"beatCount", beats.size()}});
    }

    const auto policy = p.hasProperty("otherContent") ? stringField(p, "otherContent") : String("time");
    require(policy == "time" || policy == "bars", "Choose time or bars for other content");
    const double firstSecondsAbsolute = start + firstSeconds;
    double firstBeat = before.toBeats(te::TimePosition::fromSeconds(firstSecondsAbsolute)).inBeats();
    std::vector<TempoPoint> points;
    for (const auto& point : previousPoints) if (point.beat < firstBeat - timelineEpsilon) points.push_back(point);
    // Land the first detected beat on the beat grid, as Logic's Smart Tempo does: otherwise every bar line after it
    // sits a fraction of a beat off the grid and quantized views (score, piano roll snap) drift against the bars.
    // Only the tempo of the segment leading into the first beat changes; its time span is kept.
    bool snapped = false;
    if (!points.empty() && beats.size() > 1) {
        auto& lead = points.back();
        const double leadSeconds = before.toTime(te::BeatPosition::fromBeats(lead.beat)).inSeconds();
        const double span = firstSecondsAbsolute - leadSeconds;
        const double performanceBpm = 60 * unit / ((double)beats[1]["seconds"] - firstSeconds);
        if (span > 1e-6) {
            double target = std::round((lead.beat + span * performanceBpm / 60) / unit) * unit;
            while (target <= lead.beat + timelineEpsilon) target += unit;
            const double leadBpm = 60 * (target - lead.beat) / span;
            if (leadBpm >= te::TempoSetting::minBPM && leadBpm <= std::min(400.0, (double)te::TempoSetting::maxBPM)) {
                lead = {lead.beat, leadBpm, 1.f, {}};
                firstBeat = target;
                snapped = true;
            }
        }
    }
    if (!snapped && !points.empty() && points.back().curve == 0)
        points.back().endBpm = edit->tempoSequence.getBeatsPerSecondAt(te::TimePosition::fromSeconds(firstSecondsAbsolute)) * 60;
    for (int i = 0; i < beats.size(); ++i) {
        const auto left = i + 1 < beats.size() ? i : i - 1;
        const auto right = left + 1;
        const double interval = (double)beats[right]["seconds"] - (double)beats[left]["seconds"];
        const double bpm = i + 1 == beats.size() ? edit->tempoSequence.getBeatsPerSecondAt(
            te::TimePosition::fromSeconds(start + (double)beats[i]["seconds"])) * 60 : 60 * unit / interval;
        points.push_back({firstBeat + i * unit, bpm, 1.f, {}});
    }
    const double endBeat = points.back().beat;
    for (const auto& point : previousPoints) if (point.beat > endBeat + timelineEpsilon) points.push_back(point);
    auto newMeters = meters;
    const double barAnchor = firstBeat + downbeat * unit;
    const auto& originalMeter = edit->tempoSequence.getTimeSigAt(te::TimePosition::fromSeconds(start));
    newMeters.erase(std::remove_if(newMeters.begin(), newMeters.end(), [&](const auto& meter) {
        return meter.beat > 0 && meter.beat >= barAnchor - timelineEpsilon && meter.beat <= endBeat;
    }), newMeters.end());
    if (barAnchor > timelineEpsilon) newMeters.push_back({barAnchor, beatsPerBar, originalMeter.denominator.get(), false});
    else newMeters.front() = {0, beatsPerBar, originalMeter.denominator.get(), false};
    std::sort(newMeters.begin(), newMeters.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    applyPerformanceTempo(*source, policy, points, newMeters);
    storeCurve(*source, curve);
    return object({{"clipId", source->itemID.toString()}, {"otherContent", policy}, {"firstBeat", firstBeat},
        {"barAnchorBeat", barAnchor}, {"beatCount", beats.size()}});
}

void Session::applyPerformanceTempo(te::Clip& source, const String& policy,
                                    const std::vector<TempoPoint>& points, const std::vector<MeterPoint>& newMeters) {
    for (auto* track : te::getAudioTracks(*edit)) require(!isFrozenTrack(*track), "Unfreeze tracks before changing the tempo");
    const auto previousPoints = readTempoPoints(edit->tempoSequence);
    const auto before = makeTempoSequence(previousPoints, readMeterPoints(edit->tempoSequence));
    const auto prospective = makeTempoSequence(points, newMeters);
    validateHarmony(readHarmony(*edit), prospective);
    require(prospective.toTime(te::BeatPosition::fromBeats(points.back().beat)) < te::Edit::getMaximumEditEnd(), "Tempo map exceeds project time limits");
    std::vector<MidiTimes> midiTimes;
    std::vector<AbsoluteWarp> warpTimes;
    std::vector<std::pair<te::Clip*, te::ClipPosition>> positions;
    std::vector<te::Clip*> absoluteSynced;
    auto& transport = edit->getTransport();
    const auto oldPlayhead = transport.getPosition(), oldStart = transport.startPosition.get();
    const auto oldLoop = transport.getLoopRange();
    for (auto* track : te::getAudioTracks(*edit)) for (auto* other : track->getClips()) {
        if (other != &source && policy == "bars") {
            if (other->getSyncType() == te::Clip::syncAbsolute) absoluteSynced.push_back(other);
            continue;
        }
        positions.emplace_back(other, other->getPosition());
        if (auto* midi = dynamic_cast<te::MidiClip*>(other)) midiTimes.emplace_back(*midi);
        else if (auto* wave = dynamic_cast<te::WaveAudioClip*>(other); wave && warpState(*wave).isValid()) warpTimes.emplace_back(*wave);
    }
    stopTakePreview();
    te::EditTimecodeRemapperSnapshot remap;
    if (policy == "bars") remap.savePreChangeState(*edit);
    for (auto* other : absoluteSynced) other->setSyncType(te::Clip::syncBarsBeats);
    replaceTempoPoints(*edit, points);
    replaceMeterPoints(*edit, newMeters);
    if (policy == "bars") remap.remapEdit(*edit);
    for (auto* other : absoluteSynced) other->setSyncType(te::Clip::syncAbsolute);
    for (const auto& [other, position] : positions) other->setPosition(position);
    const auto beatAt = [&](double seconds) { return prospective.toBeats(te::TimePosition::fromSeconds(seconds)).inBeats(); };
    for (auto& saved : midiTimes) saved.restore(beatAt, true);
    for (auto& saved : warpTimes) saved.restore(before, prospective, previousPoints, points);
    const auto newPlayhead = transport.getPosition(), newStart = transport.startPosition.get();
    const auto newLoop = transport.getLoopRange();
    if (oldPlayhead != newPlayhead || oldStart != newStart || oldLoop != newLoop)
        edit->getUndoManager().perform(new CallbackAction([&transport, newPlayhead, newStart, newLoop] {
            transport.startPosition = newStart;
            transport.setLoopRange(newLoop);
            transport.setPosition(newPlayhead);
        }, [&transport, oldPlayhead, oldStart, oldLoop] {
            transport.startPosition = oldStart;
            transport.setLoopRange(oldLoop);
            transport.setPosition(oldPlayhead);
        }));
}

void Session::collectSmartTempo() {
    if (pendingSmartTempo.empty() || requestActive || edit->getTransport().isRecording()) return;
    for (auto& job : jobs) if (!job->collected) return;
    const auto [project, id] = pendingSmartTempo.front();
    pendingSmartTempo.erase(pendingSmartTempo.begin());
    if (project != edit->state) return;
    try { executeSmartTempo("tempo.detect_curve", object({{"clipId", id}})); }
    catch (const std::exception& error) { recordingNotice = String::fromUTF8("智能速度分析失败 · ") + String::fromUTF8(error.what()); }
}
}
