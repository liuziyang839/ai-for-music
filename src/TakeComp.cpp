#include "Commands.h"
#include <algorithm>

namespace afm {
using namespace juce;

namespace {
constexpr double epsilon = 1e-6;
constexpr int maxSections = 512;
const Identifier takeType("AFM_TAKE"), sectionType("AFM_COMP_SECTION");

struct Section {
    double start, end;
    int take;
    bool operator==(const Section&) const = default;
};

ValueTree findTake(const ValueTree& stack, int index) {
    for (const auto& child : stack)
        if (child.hasType(takeType) && (int)child["takeId"] == index) return child;
    return {};
}

std::vector<Section> sections(const ValueTree& stack) {
    std::vector<Section> result;
    for (const auto& child : stack) if (child.hasType(sectionType))
        result.push_back({(double)child["start"], (double)child["end"], (int)child["takeId"]});
    return result;
}

void writeSections(ValueTree stack, const std::vector<Section>& ranges, UndoManager& undo) {
    for (int i = stack.getNumChildren(); --i >= 0;)
        if (stack.getChild(i).hasType(sectionType)) stack.removeChild(i, &undo);
    for (const auto& s : ranges) {
        ValueTree section(sectionType);
        section.setProperty("start", s.start, nullptr);
        section.setProperty("end", s.end, nullptr);
        section.setProperty("takeId", s.take, nullptr);
        stack.addChild(section, -1, &undo);
    }
}

void appendSection(std::vector<Section>& output, Section section) {
    if (section.end <= section.start + epsilon) return;
    if (!output.empty() && output.back().take == section.take && std::abs(output.back().end - section.start) <= epsilon)
        output.back().end = section.end;
    else output.push_back(section);
}

std::vector<Section> replaceSection(const std::vector<Section>& original, Section replacement) {
    std::vector<Section> result;
    bool inserted = false;
    for (const auto& s : original) {
        if (s.end <= replacement.start + epsilon) appendSection(result, s);
        else if (s.start >= replacement.end - epsilon) {
            if (!inserted) { appendSection(result, replacement); inserted = true; }
            appendSection(result, s);
        } else {
            appendSection(result, {s.start, replacement.start, s.take});
            if (!inserted) { appendSection(result, replacement); inserted = true; }
            appendSection(result, {replacement.end, s.end, s.take});
        }
    }
    if (!inserted) appendSection(result, replacement);
    return result;
}

ValueTree makeTake(te::Edit& edit, const File& file, double offset, double end, const String& name, int index, double start = 0) {
    ValueTree state(takeType);
    state.setProperty("takeId", index, nullptr);
    state.setProperty("name", name, nullptr);
    state.setProperty("offset", offset, nullptr);
    state.setProperty("length", end, nullptr);
    if (start != 0) state.setProperty("start", start, nullptr);
    te::SourceFileReference(edit, state, te::IDs::source).setToFile(file, te::SourceFileReference::PathStyle::chooseBest, false);
    return state;
}

ValueTree makeStack(double duration, double capture = 0.0) {
    ValueTree stack("AFM_TAKE_STACK");
    stack.setProperty("duration", duration, nullptr);
    stack.setProperty("captureSeconds", capture, nullptr);
    stack.setProperty("crossfadeMs", 8.0, nullptr);
    return stack;
}

int takeCount(const ValueTree& stack) {
    int count = 0;
    for (const auto& child : stack) if (child.hasType(takeType)) ++count;
    return count;
}

void setPartTempo(te::WaveAudioClip& clip, double bpm) {
    const auto source = te::AudioFile(clip.edit.engine, clip.getCurrentSourceFile());
    if (source.isValid()) clip.getLoopInfo().setBpm(bpm, source.getInfo());
}

void rebuildComp(te::ContainerClip& comp, const ValueTree& stack, const std::vector<Section>& ranges, double fadeMs) {
    struct Part {
        File file;
        String name;
        double start, end, offset, availableStart, availableEnd, in = 0, out = 0;
    };
    std::vector<Part> parts;
    require(!ranges.empty() && ranges.size() <= maxSections, "Use 1..512 comp sections");
    for (const auto& range : ranges) {
        auto take = findTake(stack, range.take);
        auto file = takeFile(comp.edit, take);
        const double first = take["start"], last = take["length"];
        require(file.existsAsFile(), "The selected take's audio file is missing");
        require(range.start >= first - epsilon && range.end <= last + epsilon && range.end > range.start,
            "Comp range extends beyond the recorded take");
        parts.push_back({file, take["name"].toString(), range.start, range.end, (double)take["offset"], first, last});
    }
    for (size_t i = 1; i < parts.size(); ++i) {
        auto& left = parts[i - 1];
        auto& right = parts[i];
        const auto boundary = right.start;
        if (std::abs(left.end - boundary) > epsilon) continue;
        // Cross the boundary only where both files have samples. A take that
        // stops at the seam can still crossfade on the earlier side.
        const auto before = jmax(0.0, jmin(fadeMs * 0.0005, (ranges[i - 1].end - ranges[i - 1].start) * 0.5, boundary - right.availableStart));
        const auto after = jmax(0.0, jmin(fadeMs * 0.0005, (ranges[i].end - ranges[i].start) * 0.5, left.availableEnd - boundary));
        left.end += after;
        right.start -= before;
        left.out = right.in = before + after;
    }
    const auto oldClips = comp.getClips();
    Array<te::WaveAudioClip*> created;
    try {
        for (const auto& part : parts) {
            auto child = te::insertWaveClip(comp, part.name, part.file,
                {{te::TimePosition::fromSeconds(part.start), te::TimePosition::fromSeconds(part.end)},
                 te::TimeDuration::fromSeconds(jmax(0.0, part.offset + part.start))}, te::DeleteExistingClips::no);
            require(child != nullptr, "Could not build the comp audio section");
            created.add(child.get());
            child->setSyncType(te::Clip::syncAbsolute);
            // The container's offset node moves its children in beat time.
            // Match the child's source tempo to the project to play the samples
            // at their original speed while using that beat-time graph.
            child->setUsesProxy(false);
            setPartTempo(*child, comp.edit.tempoSequence.getTempo(0)->getBpm());
            child->setAutoTempo(true);
            child->setAutoPitch(false);
            child->setAutoCrossfade(false);
            child->setGainDB(comp.getGainDB());
            child->setFadeInType(te::AudioFadeCurve::convex);
            child->setFadeOutType(te::AudioFadeCurve::convex);
            child->setFadeIn(te::TimeDuration::fromSeconds(part.in));
            child->setFadeOut(te::TimeDuration::fromSeconds(part.out));
        }
    } catch (...) {
        for (auto* child : created) child->removeFromParent();
        throw;
    }
    for (auto* old : oldClips) old->removeFromParent();
    comp.edit.restartPlayback();
}

te::ContainerClip& replaceWithComp(te::AudioTrack& owner, te::WaveAudioClip& original, ValueTree stack,
                                   const std::vector<Section>& ranges, double length) {
    auto& undo = owner.edit.getUndoManager();
    auto pos = original.getPosition();
    pos = {{pos.getStart(), pos.getStart() + te::TimeDuration::fromSeconds(length)}, {}};
    auto* replacement = te::insertNewClip(owner, te::TrackItem::Type::container, original.getName(), pos);
    auto* comp = dynamic_cast<te::ContainerClip*>(replacement);
    require(comp != nullptr, "Could not create a take stack");
    try {
        comp->setSyncType(te::Clip::syncAbsolute);
        comp->setAutoTempo(false);
        comp->setAutoPitch(false);
        comp->setAutoCrossfade(false);
        comp->setColour(original.getColour());
        comp->setMuted(original.isMuted());
        comp->setGainDB(original.getGainDB());
        comp->setFadeIn(original.getFadeIn());
        comp->setFadeOut(original.getFadeOut());
        comp->setFadeInType(original.getFadeInType());
        comp->setFadeOutType(original.getFadeOutType());
        comp->state.addChild(stack, -1, &undo);
        rebuildComp(*comp, stack, ranges, (double)stack["crossfadeMs"]);
        writeSections(stack, ranges, undo);
    } catch (...) {
        comp->removeFromParent();
        throw;
    }
    original.removeFromParent();
    return *comp;
}

bool supportsTakeImport(const te::WaveAudioClip& clip) {
    return !clip.getAutoTempo() && !clip.getAutoPitch() && !clip.getWarpTime() && !clip.isLooping()
        && !clip.getIsReversed() && !clip.effectsEnabled() && !clip.getAutoCrossfade()
        && clip.getPan() == 0 && clip.getPitchChange() == 0
        && clip.getFadeInBehaviour() == te::AudioClipBase::gainFade && clip.getFadeOutBehaviour() == te::AudioClipBase::gainFade
        && std::abs(clip.getSpeedRatio() - 1.0) < epsilon;
}
}

File takeFile(te::Edit& edit, const ValueTree& take) {
    return te::SourceFileReference::findFileFromString(edit, take[te::IDs::source].toString());
}

var takeStackSnapshot(te::Clip& clip) {
    const auto stack = takeStack(clip);
    if (!stack.isValid()) return {};
    const auto position = clip.getPosition();
    const auto offset = position.offset.inSeconds();
    const auto visibleEnd = offset + position.getLength().inSeconds();
    const auto beat = [&](double source) {
        return timeBeat(clip.edit, position.getStart() + te::TimeDuration::fromSeconds(source - offset));
    };
    Array<var> takes, active;
    for (const auto& child : stack) if (child.hasType(takeType)) {
        const auto file = takeFile(clip.edit, child);
        const auto start = jlimit(offset, visibleEnd, (double)child["start"]);
        const auto end = jlimit(start, visibleEnd, (double)child["length"]);
        takes.add(object({{"takeId", (int)child["takeId"]}, {"name", child["name"].toString()},
            {"startBeat", beat(start)}, {"endBeat", beat(end)}, {"file", file.getFullPathName()},
            {"missing", !file.existsAsFile()}}));
    }
    for (const auto& range : sections(stack)) {
        const auto start = jmax(range.start, offset), end = jmin(range.end, visibleEnd);
        if (end > start + epsilon)
            active.add(object({{"takeId", range.take}, {"startBeat", beat(start)}, {"endBeat", beat(end)}}));
    }
    return object({{"takes", takes}, {"sections", active}, {"crossfadeMs", (double)stack["crossfadeMs"]}});
}

void setTakeCompGain(te::AudioClipBase& clip, float gain) {
    if (auto* comp = dynamic_cast<te::ContainerClip*>(&clip); comp && takeStack(clip).isValid())
        for (auto* part : comp->getClips())
            if (auto* audio = dynamic_cast<te::AudioClipBase*>(part)) audio->setGainDB(gain);
}

void updateTakeCompTempo(te::Edit& edit) {
    const auto bpm = edit.tempoSequence.getTempo(0)->getBpm();
    for (auto* track : te::getAudioTracks(edit))
        for (auto* clip : track->getClips())
            if (auto* comp = dynamic_cast<te::ContainerClip*>(clip); comp && takeStack(*clip).isValid())
                for (auto* child : comp->getClips())
                    if (auto* wave = dynamic_cast<te::WaveAudioClip*>(child)) setPartTempo(*wave, bpm);
}

void Session::adoptAudioTakes(te::AudioTrack& track, te::WaveAudioClip& wave, double captureSeconds, bool keepCurrent) {
    Array<File> files;
    files.add(wave.getCurrentSourceFile());
    for (const auto& take : wave.state.getChildWithName(te::IDs::TAKES))
        if (auto file = takeFile(*edit, take); file.existsAsFile()) files.addIfNotAlreadyThere(file);
    Array<ValueTree> captured;
    double longest = 0;
    int selected = 0, longestTake = 0;
    for (const auto& file : files) {
        te::AudioFile source(engine, file);
        const auto length = jmin(captureSeconds, source.getLength());
        if (!source.isValid() || length <= 0.01) continue;
        const auto number = captured.size() + 1;
        captured.add(makeTake(*edit, file, 0, length, "Take " + String(number), number));
        if (selected == 0 || (!keepCurrent && (length >= captureSeconds - 0.015 || length > longest + epsilon))) selected = number;
        if (length > longest) longestTake = number;
        longest = jmax(longest, length);
    }
    if (captured.isEmpty()) return;
    require(captured.size() <= maxAudioTakes, "Too many takes for one take stack");

    auto& undo = edit->getUndoManager();
    for (auto* c : track.getClips()) {
        auto* comp = dynamic_cast<te::ContainerClip*>(c);
        if (!comp || std::abs((comp->getPosition().getStart() - wave.getPosition().getStart()).inSeconds()) > 0.001) continue;
        auto stack = takeStack(*comp);
        const double previous = stack["duration"];
        const int count = takeCount(stack);
        const auto position = comp->getPosition();
        if (keepCurrent || !stack.isValid() || count + captured.size() > maxAudioTakes
            || std::abs((double)stack["captureSeconds"] - captureSeconds) > 0.001
            || std::abs(position.offset.inSeconds()) > epsilon || std::abs(position.getLength().inSeconds() - previous) > 0.001)
            continue;
        int index = count + 1, extension = count + longestTake;
        for (auto take : captured) {
            take.setProperty("takeId", index, nullptr);
            take.setProperty("name", "Take " + String(index++), nullptr);
            stack.addChild(take, -1, &undo);
        }
        if (longest > previous + epsilon) {
            auto ranges = sections(stack);
            appendSection(ranges, {previous, longest, extension});
            rebuildComp(*comp, stack, ranges, (double)stack["crossfadeMs"]);
            writeSections(stack, ranges, undo);
            stack.setProperty("duration", longest, &undo);
            comp->setEnd(position.getStart() + te::TimeDuration::fromSeconds(longest), true);
        }
        wave.removeFromParent();
        return;
    }

    auto stack = makeStack(longest, captureSeconds);
    for (auto take : captured) stack.addChild(take, -1, nullptr);
    // If the final full take is short by one input block, keep the best
    // covered duration instead of asking a child to read past its file.
    const auto activeLength = (double)findTake(stack, selected)["length"];
    auto ranges = std::vector<Section>{{0, activeLength, selected}};
    if (!keepCurrent && longest > activeLength + epsilon)
        for (const auto& take : captured) if ((double)take["length"] >= longest - epsilon) {
            appendSection(ranges, {activeLength, longest, (int)take["takeId"]}); break;
        }
    replaceWithComp(track, wave, stack, ranges, keepCurrent ? wave.getPosition().getLength().inSeconds() : longest);
}

void Session::restoreLegacyTakes() {
    for (auto* track : te::getAudioTracks(*edit)) {
        const auto clips = track->getClips();
        for (auto* clip : clips) if (auto* wave = dynamic_cast<te::WaveAudioClip*>(clip);
            wave && wave->state.getChildWithName(te::IDs::TAKES).getNumChildren() > 1 && supportsTakeImport(*wave)
                && std::abs(wave->getPosition().offset.inSeconds()) <= epsilon && wave->getCurrentSourceFile().existsAsFile()) {
            try { adoptAudioTakes(*track, *wave, wave->getPosition().getLength().inSeconds(), true); }
            catch (const std::exception&) { recordingNotice = "Some older audio takes could not be opened"; }
        }
    }
}

void Session::applyAudioPunch(te::WaveAudioClip& captured, te::TimeRange range) {
    const auto raw = captured.getPosition();
    const auto covered = raw.time.getIntersectionWith(range);
    if (covered.getLength().inSeconds() <= 0.01) {
        captured.removeFromParent();
        return;
    }
    const auto source = captured.getCurrentSourceFile();
    const auto sourceOffset = raw.offset + (covered.getStart() - raw.getStart());
    captured.setSyncType(te::Clip::syncAbsolute);
    captured.setPosition({covered, sourceOffset});
    captured.setName("Punch · " + captured.getName());
    auto& owner = *dynamic_cast<te::AudioTrack*>(captured.getTrack());
    te::Clip::Array originals;
    for (auto* clip : owner.getClips())
        if (clip != &captured && !clip->isMuted() && clip->getPosition().time.overlaps(covered)) originals.add(clip);
    if (originals.isEmpty()) return;

    auto& undo = edit->getUndoManager();
    if (originals.size() == 1 && originals[0]->getPosition().time.contains(covered)) {
        auto* original = originals[0].get();
        auto* comp = dynamic_cast<te::ContainerClip*>(original);
        auto* wave = dynamic_cast<te::WaveAudioClip*>(original);
        auto stack = takeStack(*original);
        const auto pos = original->getPosition();
        const auto origin = comp ? pos.getStartOfSource() : pos.getStart();
        const auto localStart = (covered.getStart() - origin).inSeconds();
        const auto localEnd = (covered.getEnd() - origin).inSeconds();
        const auto addPunchTake = [&](int id) {
            return makeTake(*edit, source, sourceOffset.inSeconds() - localStart, localEnd, "Punch " + String(id), id, localStart);
        };
        if (comp && stack.isValid() && localStart >= 0 && localEnd <= (double)stack["duration"] + epsilon && takeCount(stack) < maxAudioTakes) {
            const auto number = takeCount(stack) + 1;
            const auto take = addPunchTake(number);
            const auto updated = replaceSection(sections(stack), {localStart, localEnd, number});
            stack.addChild(take, -1, &undo);
            try { rebuildComp(*comp, stack, updated, (double)stack["crossfadeMs"]); }
            catch (...) { stack.removeChild(take, &undo); throw; }
            writeSections(stack, updated, undo);
            captured.removeFromParent();
            return;
        }
        if (wave && supportsTakeImport(*wave) && pos.offset.inSeconds() >= 0) {
            const te::AudioFile file(engine, wave->getCurrentSourceFile());
            const auto duration = pos.getLength().inSeconds();
            const auto oldEnd = jmin(duration, file.getLength() - pos.offset.inSeconds());
            if (file.isValid() && oldEnd > epsilon) {
                stack = makeStack(duration);
                stack.addChild(makeTake(*edit, file.getFile(), pos.offset.inSeconds(), oldEnd, wave->getName(), 1), -1, nullptr);
                stack.addChild(addPunchTake(2), -1, nullptr);
                replaceWithComp(owner, *wave, stack, replaceSection({{0, oldEnd, 1}}, {localStart, localEnd, 2}), duration);
                captured.removeFromParent();
                return;
            }
        }
    }

    // A recording across several events is a single new event. Only trim
    // the intersections; all original sources are retained for undo.
    for (auto* original : originals) {
        const auto time = original->getPosition().time;
        if (time.getStart() < covered.getStart() && time.getEnd() > covered.getEnd())
            require(!original->isGrouped() && time.reduced(te::TimeDuration::fromSeconds(0.001)).contains(covered.getStart()),
                "Cannot split an existing event at the punch boundary");
    }
    for (auto* original : originals) te::deleteRegion(*original, covered);
}

void Session::stopTakePreview() {
    if (!takePreviewSource) return;
    engine.getDeviceManager().deviceManager.removeAudioCallback(&takePreviewPlayer);
    takePreviewPlayer.setSource(nullptr);
    takePreview.setSource(nullptr);
    takePreviewSource.reset();
    takePreviewState = var();
}

var Session::executeTakes(const String& method, const var& p) {
    if (method == "takes.audition_stop") { stopTakePreview(); return true; }
    auto* base = clip(stringField(p, "clipId"));
    if (method == "takes.get") {
        auto result = takeStackSnapshot(*base);
        require(result.isObject(), "This clip has no take stack");
        return result;
    }
    require(!edit->getTransport().isRecording(), "Stop recording before editing takes");
    auto* track = dynamic_cast<te::AudioTrack*>(base->getTrack());
    require(track != nullptr, "Take stacks require an audio clip on a track");
    requireEditableClips(*track);
    auto& undo = edit->getUndoManager();
    auto stack = takeStack(*base);
    auto* comp = dynamic_cast<te::ContainerClip*>(base);
    if (method == "takes.import") {
        auto* original = dynamic_cast<te::WaveAudioClip*>(base);
        require((comp && stack.isValid()) || (original && supportsTakeImport(*original)),
            "Choose an unwarped audio clip to add a take");
        const auto file = File(stringField(p, "path"));
        te::AudioFile audio(engine, file);
        require(audio.isValid() && audio.getLength() > 0.01, "Unsupported take audio file");
        const auto offset = p.hasProperty("offsetSeconds") ? numberField(p, "offsetSeconds", 0, audio.getLength()) : 0.0;
        const auto pos = base->getPosition();
        const double duration = stack.isValid() ? (double)stack["duration"] : pos.getLength().inSeconds();
        const auto length = jmin(duration, audio.getLength() - offset);
        require(length > 0.01, "This take has no audio after its source offset");
        const auto count = stack.isValid() ? takeCount(stack) : 1;
        require(count < maxAudioTakes, "Too many takes for one take stack");
        const auto name = p.hasProperty("name") ? stringField(p, "name").substring(0, 128) : file.getFileNameWithoutExtension();
        auto assets = projectFolder.getChildFile("Assets");
        require(assets.createDirectory().wasOk(), "Could not prepare take assets");
        auto destination = assets.getNonexistentChildFile(file.getFileNameWithoutExtension().substring(0, 70), file.getFileExtension(), false);
        require(file.copyFileTo(destination), "Could not copy the take into the project");
        try {
            if (!comp) {
                auto sourceFile = original->getCurrentSourceFile();
                te::AudioFile source(engine, sourceFile);
                require(source.isValid() && pos.offset.inSeconds() >= 0, "The original clip's audio is missing");
                const auto covered = jmin(duration, source.getLength() - pos.offset.inSeconds());
                require(covered > 0.01, "The original clip has no audible source range");
                stack = makeStack(duration);
                stack.addChild(makeTake(*edit, sourceFile, pos.offset.inSeconds(), covered, original->getName(), 1), -1, nullptr);
                comp = &replaceWithComp(*track, *original, stack, {{0, covered, 1}}, duration);
            }
            stack.addChild(makeTake(*edit, destination, offset, length, name, count + 1), -1, &undo);
        } catch (...) {
            destination.deleteFile();
            throw;
        }
        return object({{"clipId", comp->itemID.toString()}, {"takeId", count + 1}});
    }

    require(comp && stack.isValid(), "This clip has no take stack");
    if (method == "takes.crossfade_set") {
        const auto ms = numberField(p, "milliseconds", 0, 100);
        if (std::abs(ms - (double)stack["crossfadeMs"]) > epsilon) {
            rebuildComp(*comp, stack, sections(stack), ms);
            stack.setProperty("crossfadeMs", ms, &undo);
        }
        return true;
    }
    const auto index = integerField(p, "takeId", 1, maxAudioTakes);
    auto take = findTake(stack, index);
    require(take.isValid(), "Take not found");
    if (method == "takes.rename") { take.setProperty("name", stringField(p, "name").substring(0, 128), &undo); return true; }
    const bool audition = method == "takes.audition";
    require(audition || method == "takes.choose", "Unknown take method");
    const auto position = comp->getPosition();
    const auto offset = position.offset.inSeconds();
    const auto last = offset + position.getLength().inSeconds();
    const double firstAvailable = take["start"];
    const auto available = (double)take["length"];
    const bool range = p.hasProperty("startBeat") || p.hasProperty("endBeat");
    const auto local = [&](const Identifier& key) {
        return (beatTime(*edit, numberField(p, key, 0, 1000000)) - position.getStart()).inSeconds() + offset;
    };
    const double start = range ? local("startBeat") : jmax(offset, firstAvailable);
    const double end = range ? local("endBeat") : jmin(last, available);
    require(start >= offset - epsilon && end <= last + epsilon && end > start + epsilon, "Choose a range inside the visible clip");
    require(start >= firstAvailable - epsilon && end <= available + epsilon, "Selection extends beyond this take");
    if (audition) {
        require(!edit->getTransport().isPlaying(), "Stop playback before previewing a take");
        auto& devices = engine.getDeviceManager().deviceManager;
        require(devices.getCurrentAudioDevice() != nullptr, "No audio output device for take preview");
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(takeFile(*edit, take)));
        require(reader && reader->sampleRate > 0, "Take audio is unavailable");
        const auto sampleRate = reader->sampleRate;
        const auto sourceOffset = (double)take["offset"];
        const auto first = (int64)std::llround((sourceOffset + start) * sampleRate);
        const auto frames = jmin(reader->lengthInSamples, (int64)std::llround((sourceOffset + end) * sampleRate)) - first;
        require(first >= 0 && frames > 0, "Take audio is unavailable");
        stopTakePreview();
        if (!takePreviewThread.isThreadRunning()) takePreviewThread.startThread();
        takePreviewSource = std::make_unique<AudioFormatReaderSource>(new AudioSubsectionReader(reader.release(), first, frames, true), true);
        takePreview.setSource(takePreviewSource.get(), 16384, &takePreviewThread, sampleRate, 2);
        takePreview.setGain(0.5f);
        takePreviewPlayer.setSource(&takePreview);
        devices.addAudioCallback(&takePreviewPlayer);
        takePreviewState = object({{"clipId", comp->itemID.toString()}, {"takeId", index}});
        takePreview.start();
        return takePreviewState;
    }
    const auto previous = sections(stack);
    auto updated = replaceSection(previous, {jmax(0.0, start), jmin(end, available), index});
    if (updated != previous) {
        rebuildComp(*comp, stack, updated, (double)stack["crossfadeMs"]);
        writeSections(stack, updated, undo);
    }
    return takeStackSnapshot(*comp);
}
}
