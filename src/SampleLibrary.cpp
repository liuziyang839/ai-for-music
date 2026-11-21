#include "Commands.h"
#include "SampleLibrary.h"
#include "PitchTypes.h"

#include <regex>

namespace afm {
using namespace juce;

namespace {
constexpr int classificationVersion = 1;

var serialize(const LibraryItem& item) {
    auto row = object({{"path", item.path}, {"filename", item.filename}, {"folder", item.folder},
        {"pack", item.pack}, {"category", item.category}, {"kind", item.kind},
        {"bpm", item.bpm > 0 ? var(item.bpm) : var()}, {"key", item.key.isNotEmpty() ? var(item.key) : var()},
        {"durationSeconds", item.durationSeconds}, {"sampleRate", item.sampleRate}, {"channels", item.channels}});
    if (item.kind == "midi") row.getDynamicObject()->setProperty("folderCategory", item.folderCategory);
    return row;
}

StringArray words(const String& name) {
    StringArray result;
    String token;
    const auto flush = [&] {
        if (token.isNotEmpty()) result.add(token.toLowerCase());
        token.clear();
    };
    auto cursor = name.getCharPointer();
    juce_wchar previous = 0;
    while (!cursor.isEmpty()) {
        const auto ch = cursor.getAndAdvance();
        const auto next = *cursor;
        const bool digit = CharacterFunctions::isDigit(ch);
        if (!CharacterFunctions::isLetterOrDigit(ch)) {
            flush();
            previous = 0;
            continue;
        }
        if (previous && (digit != CharacterFunctions::isDigit(previous)
                || (CharacterFunctions::isUpperCase(ch) && (CharacterFunctions::isLowerCase(previous)
                    || (CharacterFunctions::isUpperCase(previous) && CharacterFunctions::isLowerCase(next))))))
            flush();
        token += String::charToString(ch);
        previous = ch;
    }
    flush();
    return result;
}

String categoryOf(const String& name, const StringArray& tokens) {
    const auto has = [&](std::initializer_list<const char*> names) {
        return std::any_of(names.begin(), names.end(), [&](const char* word) { return tokens.contains(word); });
    };
    const auto zh = [&](const char8_t* word) { return name.contains(String::fromUTF8(reinterpret_cast<const char*>(word))); };
    if (has({"kick", "kicks", "kik", "kiks", "bd"}) || zh(u8"底鼓")) return "kick";
    if (has({"snare", "snares", "snr", "sd"}) || zh(u8"军鼓")) return "snare";
    if (has({"clap", "claps", "snap", "snaps"}) || zh(u8"拍手")) return "clap";
    if (has({"oh", "openhat", "openhats", "open"}) || zh(u8"开镲")) return "hihat_open";
    if (has({"hh", "hat", "hats", "hihat", "hihats", "ch", "closed", "closedhat", "closedhats"}) || zh(u8"踩镲")) return "hihat_closed";
    if (has({"tom", "toms", "floor"}) || zh(u8"通鼓")) return "tom";
    if (has({"crash", "crashes"})) return "crash";
    if (has({"ride", "rides"})) return "ride";
    if (has({"cymbal", "cymbals", "china", "splash"}) || zh(u8"镲")) return "cymbal";
    if (has({"perc", "percs", "percussion", "shaker", "shakers", "rim", "rimshot", "conga", "congas",
             "bongo", "bongos", "tamb", "tambourine", "cowbell", "cowbells"}) || zh(u8"打击乐")) return "perc";
    if (has({"808", "sub", "subs"})) return "808";
    if (has({"bass", "basses"}) || zh(u8"贝斯")) return "bass";
    if (has({"synth", "synths", "lead", "leads", "pluck", "plucks", "pad", "pads", "arp", "arps",
             "chord", "chords", "stab", "stabs"})) return "synth";
    if (has({"keys", "piano", "pianos", "organ", "rhodes"}) || zh(u8"钢琴")) return "keys";
    if (has({"guitar", "guitars"}) || zh(u8"吉他")) return "guitar";
    if (has({"string", "strings", "violin", "violins", "cello", "cellos"})) return "strings";
    if (has({"brass", "horn", "horns", "sax", "flute", "flutes"})) return "brass";
    if (has({"vocal", "vocals", "vox", "voice", "chant", "chants", "adlib", "adlibs"}) || zh(u8"人声")) return "vocal";
    if (has({"fx", "sfx", "effects", "riser", "risers", "uplifter", "downlifter", "sweep", "sweeps",
             "impact", "impacts", "whoosh", "noise", "texture", "textures", "atmos", "ambience", "foley", "field"})
             || zh(u8"音效") || zh(u8"氛围") || zh(u8"自然音")) return "fx";
    return {};
}

bool drumCategory(const String& category) {
    return category == "kick" || category == "snare" || category == "clap" || category.startsWith("hihat_")
        || category == "tom" || category == "crash" || category == "ride" || category == "cymbal"
        || category == "perc" || category == "808" || category == "fill" || category == "drum";
}

void classify(LibraryItem& item, const File& path, const File& root) {
    const auto components = StringArray::fromTokens(path.getRelativePathFrom(root), "/\\", "");
    item.pack = components.size() > 1 ? components[0] : root.getFileName();
    const auto filename = path.getFileNameWithoutExtension();
    auto tokens = words(filename);
    auto category = categoryOf(filename, tokens);
    const auto structural = [](const StringArray& level) -> String {
        if (level.contains("fill") || level.contains("fills")) return "fill";
        if (level.contains("drum") || level.contains("drums") || level.contains("beat") || level.contains("beats")
            || level.contains("tops") || level.contains("top")) return "drum";
        if (level.contains("melody") || level.contains("melodic") || level.contains("melodies")) return "melodic";
        if (level.contains("construction") && (level.contains("kit") || level.contains("kits"))) return "construction_kit";
        return {};
    };
    const auto isLoop = [](const StringArray& level) { return level.contains("loop") || level.contains("loops"); };
    bool loop = item.bpm > 0 || isLoop(tokens);
    auto hint = structural(tokens);
    String folderInstrument, folderHint;
    for (int i = components.size() - 2; i >= 0; --i) {
        tokens = words(components[i]);
        if (i == components.size() - 2) loop |= isLoop(tokens);
        if (folderInstrument.isEmpty()) folderInstrument = categoryOf(components[i], tokens);
        if (folderHint.isEmpty()) folderHint = structural(tokens);
    }
    if (category.isEmpty()) category = folderInstrument;
    if (category.isEmpty()) category = hint.isNotEmpty() ? hint : folderHint.isNotEmpty() ? folderHint : "other";
    if (item.kind == "midi") {
        item.category = category;
        item.folderCategory = folderInstrument.isNotEmpty() ? folderInstrument
            : folderHint.isNotEmpty() ? folderHint : "other";
    } else {
        const bool drum = drumCategory(category);
        loop |= item.durationSeconds >= (drum ? 2.5 : 4.0);
        item.kind = loop ? "loop" : "oneshot";
        item.category = loop ? (drum ? "loop_drum" : "loop_melodic") : category;
    }
}

String canonicalKey(const String& value) {
    static const std::regex pattern(R"((^|[^a-z0-9])([a-g])([#b]?)[ _-]*(minor|min|major|maj|m)?($|[^a-z0-9]))",
        std::regex::icase | std::regex::optimize);
    std::smatch match;
    const auto text = value.toStdString();
    if (!std::regex_search(text, match, pattern)) return {};
    auto mode = String(match.str(4)).toLowerCase();
    return String(match.str(2)).toUpperCase() + String(match.str(3)).toLowerCase()
        + (mode.startsWith("m") && !mode.startsWith("maj") ? "m" : "");
}

bool supported(const File& path) {
    return path.hasFileExtension("wav;wave;aif;aiff;flac;ogg;mp3;mid;midi");
}

std::optional<LibraryItem> inspect(const File& path, const File& root, const DirectoryEntry& entry, AudioFormatManager& formats) {
    LibraryItem item;
    item.path = path.getFullPathName();
    item.filename = path.getFileName();
    item.folder = root.getFullPathName();
    item.size = entry.getFileSize();
    item.modified = entry.getModificationTime().toMilliseconds();
    const auto filename = path.getFileNameWithoutExtension();
    static const std::regex bpm(R"((?:^|[^0-9])([0-9]{2,3})[ _-]*bpm($|[^a-z0-9]))", std::regex::icase | std::regex::optimize);
    std::smatch match;
    const auto text = filename.toStdString();
    if (std::regex_search(text, match, bpm)) item.bpm = String(match.str(1)).getDoubleValue();
    item.key = canonicalKey(filename);
    if (path.hasFileExtension("mid;midi")) {
        FileInputStream input(path);
        MidiFile midi;
        if (!input.openedOk() || !midi.readFrom(input)) return std::nullopt;
        midi.convertTimestampTicksToSeconds();
        item.kind = "midi";
        item.durationSeconds = midi.getLastTimestamp();
    } else {
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(path));
        if (!reader || reader->sampleRate <= 0 || reader->lengthInSamples <= 0) return std::nullopt;
        item.sampleRate = reader->sampleRate;
        item.channels = (int)reader->numChannels;
        item.durationSeconds = reader->lengthInSamples / reader->sampleRate;
    }
    classify(item, path, root);
    return item;
}

Array<var> toArray(const StringArray& values) {
    Array<var> result;
    for (const auto& value : values) result.add(value);
    return result;
}

StringArray foldersFrom(const var& value) {
    const auto* array = value.getArray();
    require(array && array->size() <= 256, "folders must be an array of up to 256 absolute directories");
    StringArray folders;
    for (const auto& path : *array) {
        require(path.isString() && File::isAbsolutePath(path.toString()), "Library folders must be absolute paths");
        folders.addIfNotAlreadyThere(File(path.toString()).getFullPathName(),
#if JUCE_WINDOWS
            true
#else
            false
#endif
        );
    }
    return folders;
}

std::pair<std::shared_ptr<const LibraryIndex>, var> scanLibrary(LibraryScan& scan,
        const StringArray& folders, const std::shared_ptr<const LibraryIndex>& previous, bool rewrite) {
    const auto began = Time::getMillisecondCounterHiRes();
    auto next = std::make_shared<LibraryIndex>();
    AudioFormatManager formats;
    formats.registerBasicFormats();
    int cached = 0, updated = 0, skipped = 0, removed = 0;
    StringArray scannedFolders;
    Array<var> unavailable;
    for (const auto& location : folders) {
        const File root(location);
        if (!root.isDirectory()) { unavailable.add(location); continue; }
        int count = 0;
        for (const auto& entry : RangedDirectoryIterator(root, true, "*", File::findFiles, File::FollowSymlinks::no)) {
            if (scan.cancelled.load()) return {};
            const auto file = entry.getFile();
            if (!supported(file)) continue;
            const auto path = file.getFullPathName();
            if (next->contains(path)) continue;
            ++scan.scanned;
            if ((++count % 256) == 0)
                scan.progress.store((scannedFolders.size() + entry.getEstimatedProgress()) / folders.size());
            const auto found = previous->find(path);
            if (found != previous->end() && found->second.folder == location
                && found->second.modified == entry.getModificationTime().toMilliseconds()
                && found->second.size == entry.getFileSize()) {
                next->emplace(path, found->second);
                ++cached;
            } else if (auto item = inspect(file, root, entry, formats)) {
                next->emplace(path, std::move(*item));
                ++updated;
            } else ++skipped;
        }
        scannedFolders.add(location);
        scan.progress.store((double)scannedFolders.size() / folders.size());
    }
    for (const auto& [path, item] : *previous) {
        if (scan.cancelled.load()) return {};
        if (next->contains(path)) continue;
        if (scannedFolders.contains(item.folder)) ++removed;
        else next->emplace(path, item);
    }

    if (updated || removed || rewrite) {
        const auto file = scan.stagedIndex->getFile();
        {
            FileOutputStream output(file);
            require(output.openedOk(), "Could not stage the sample library index");
            output.writeText("[", false, false, nullptr);
            bool first = true;
            for (const auto& [path, item] : *next) {
                if (scan.cancelled.load()) return {};
                auto row = serialize(item);
                row.getDynamicObject()->setProperty("classificationVersion", classificationVersion);
                row.getDynamicObject()->setProperty("modified", item.modified);
                row.getDynamicObject()->setProperty("size", item.size);
                if (!first) output.writeText(",\n", false, false, nullptr);
                first = false;
                JSON::writeToStream(output, row, true);
            }
            output.writeText("]", false, false, nullptr);
            output.flush();
            require(output.getStatus().wasOk(), "Could not write the sample library index");
        }
    }
    return {next, object({{"ok", true}, {"scanned", scan.scanned.load()}, {"cached", cached}, {"updated", updated},
        {"removed", removed}, {"skipped", skipped}, {"total", (int)next->size()}, {"unavailableFolders", unavailable},
        {"elapsedSeconds", (Time::getMillisecondCounterHiRes() - began) / 1000.0}})};
}

class PreviewBufferReader final : public AudioFormatReader {
public:
    PreviewBufferReader(AudioBuffer<float> buffer, double rate)
        : AudioFormatReader(nullptr, "Library preview"), audio(std::move(buffer)) {
        sampleRate = rate;
        lengthInSamples = audio.getNumSamples();
        numChannels = (unsigned)audio.getNumChannels();
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples(int* const* dest, int outputs, int offset, int64 from, int count) override {
        clearSamplesBeyondAvailableLength(dest, outputs, offset, from, count, lengthInSamples);
        if (count <= 0) return true;
        for (int channel = 0; channel < std::min(outputs, (int)numChannels); ++channel)
            if (dest[channel]) FloatVectorOperations::copy(reinterpret_cast<float*>(dest[channel]) + offset,
                audio.getReadPointer(channel, (int)from), count);
        return true;
    }

private:
    AudioBuffer<float> audio;
};

std::unique_ptr<AudioFormatReader> midiPreview(const File& path) {
    FileInputStream input(path);
    MidiFile midi;
    require(input.openedOk() && midi.readFrom(input), "Library MIDI is unavailable");
    midi.convertTimestampTicksToSeconds();
    const double duration = midi.getLastTimestamp();
    require(duration > 0 && duration <= 60, "MIDI preview supports sequences up to 60 seconds");
    constexpr int rate = 48000;
    AudioBuffer<float> audio(1, (int)std::ceil(duration * rate));
    audio.clear();
    auto* samples = audio.getWritePointer(0);
    int64 sampleWork = 0;
    for (int trackIndex = 0; trackIndex < midi.getNumTracks(); ++trackIndex) {
        const auto* track = midi.getTrack(trackIndex);
        for (int i = 0; i < track->getNumEvents(); ++i) {
            const auto* event = track->getEventPointer(i);
            if (!event->message.isNoteOn()) continue;
            const auto first = jlimit(0, audio.getNumSamples(), roundToInt(event->message.getTimeStamp() * rate));
            const auto lastTime = event->noteOffObject ? event->noteOffObject->message.getTimeStamp() : duration;
            const auto last = jlimit(first, audio.getNumSamples(), roundToInt(lastTime * rate));
            sampleWork += last - first;
            require(sampleWork <= 10 * rate * 60, "MIDI preview sequence is too dense");
            const auto phase = MathConstants<double>::twoPi * MidiMessage::getMidiNoteInHertz(event->message.getNoteNumber()) / rate;
            const auto gain = .12f * event->message.getFloatVelocity();
            for (int at = first; at < last; ++at) {
                const auto envelope = std::min({1.0f, (at - first) / 144.0f, (last - at) / 240.0f});
                samples[at] += gain * envelope * (float)std::sin(phase * (at - first));
            }
        }
    }
    for (int i = 0; i < audio.getNumSamples(); ++i) samples[i] = jlimit(-1.0f, 1.0f, samples[i]);
    return std::make_unique<PreviewBufferReader>(std::move(audio), rate);
}
}

SampleLibrary::SampleLibrary(File location) : directory(std::move(location)) {
    auto loaded = std::make_shared<LibraryIndex>();
    const auto rows = JSON::parse(directory.getChildFile("index.json"));
    if (const auto* array = rows.getArray()) for (const auto& row : *array) {
        const auto path = row["path"].toString();
        if (!File::isAbsolutePath(path)) continue;
        LibraryItem item{path, row["filename"].toString(), row["folder"].toString(), row["pack"].toString(),
            row["category"].toString(), row["kind"].toString(), row["key"].toString(), (int64)row["modified"], (int64)row["size"],
            (double)row["bpm"], (double)row["durationSeconds"], (double)row["sampleRate"], (int)row["channels"], row["folderCategory"].toString()};
        const File file(path);
        if ((int)row["classificationVersion"] != classificationVersion && File::isAbsolutePath(item.folder)
            && file.isAChildOf(File(item.folder))) {
            classify(item, file, File(item.folder));
            hasLegacyClassification = true;
        }
        loaded->emplace(path, std::move(item));
    }
    index = std::move(loaded);
    annotations = JSON::parse(directory.getChildFile("annotations.json"));
    if (!annotations.isObject()) annotations = object({});
}

var SampleLibrary::item(const LibraryItem& item) const {
    auto row = serialize(item);
    const auto flags = annotations.getDynamicObject()->getProperty(Identifier(item.path));
    row.getDynamicObject()->setProperty("favorite", (bool)flags["favorite"]);
    row.getDynamicObject()->setProperty("tags", flags["tags"].isArray() ? flags["tags"] : var(Array<var>{}));
    return row;
}

SampleLibrary& Session::sampleLibrary() {
    if (!library) library = std::make_unique<SampleLibrary>(root.getChildFile(".runtime/library"));
    return *library;
}

bool Session::libraryJob(const String& id) const {
    return std::any_of(jobs.begin(), jobs.end(), [&](const auto& job) { return job->id == id && job->libraryScan; });
}

var Session::cancelLibraryScan(const String& id) {
    for (auto& job : jobs) if (job->id == id && job->libraryScan) {
        require(!job->collected, "No running sample library scan for this job");
        job->libraryScan->cancelled.store(true);
        return true;
    }
    throw std::runtime_error("Job not found");
}

void Session::updateLibraryScan(Job& job) {
    auto& scan = *job.libraryScan;
    if (scan.worker.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        auto [index, result] = scan.worker.get();
        if (scan.cancelled.load()) job.result = object({{"ok", false}, {"cancelled", true}});
        else {
            auto& library = sampleLibrary();
            if (scan.stagedIndex->getFile().existsAsFile()) {
                require(scan.stagedIndex->overwriteTargetFileWithTemporary(), "Could not publish the sample library index");
                library.hasLegacyClassification = false;
            }
            library.index = std::move(index);
            job.result = std::move(result);
        }
    } catch (const std::exception& error) {
        job.result = object({{"ok", false}, {"error", String::fromUTF8(error.what())}});
    }
    scan.stagedIndex.reset();
    job.collected = true;
}

var Session::executeLibrary(const String& method, const var& p) {
    if (method == "library.preview_status")
        return object({{"active", takePreviewState.hasProperty("path") && takePreview.isPlaying()},
            {"path", takePreviewState["path"]}, {"durationSeconds", takePreviewState["durationSeconds"]}});
    auto& library = sampleLibrary();
    auto& settings = engine.getPropertyStorage().getPropertiesFile();
    const auto configured = [&] {
        const auto saved = JSON::parse(settings.getValue("AFM_SAMPLE_LIBRARY_FOLDERS"));
        return saved.isArray() ? saved : var(Array<var>{});
    };
    if (method == "library.folders_get") return object({{"folders", configured()}});
    if (method == "library.folders_set") {
        const auto folders = toArray(foldersFrom(p["folders"]));
        settings.setValue("AFM_SAMPLE_LIBRARY_FOLDERS", JSON::toString(folders, true));
        require(settings.saveIfNeeded(), "Could not save sample library folders");
        return object({{"folders", folders}});
    }
    if (method == "library.scan") {
        const auto folders = foldersFrom(p.hasProperty("folders") ? p["folders"] : configured());
        require(!folders.isEmpty(), "Choose sample library folders to scan");
        for (auto& job : jobs)
            require(!job->libraryScan || job->collected, "A sample library scan is already running");
        require(library.directory.createDirectory().wasOk(), "Could not create the sample library index directory");
        auto job = std::make_unique<Job>();
        job->id = Uuid().toString();
        job->kind = "library.scan";
        job->libraryScan = std::make_shared<LibraryScan>();
        auto* scan = job->libraryScan.get();
        scan->stagedIndex = std::make_unique<TemporaryFile>(library.directory.getChildFile("index.json"));
        scan->worker = std::async(std::launch::async, [scan, folders, previous = library.index, rewrite = library.hasLegacyClassification] {
            return scanLibrary(*scan, folders, previous, rewrite);
        });
        const auto id = job->id;
        jobs.push_back(std::move(job));
        return jobStatus(id);
    }
    if (method == "library.tree") {
        const bool hasParent = p.hasProperty("folder");
        const auto folder = hasParent ? stringField(p, "folder") : String();
        require(!hasParent || File::isAbsolutePath(folder), "Use an absolute library folder");
        const File parent = hasParent ? File(folder) : File();
        struct Node { int count = 0; std::map<String, int> categories; };
        std::map<String, Node> nodes;
        if (!hasParent)
            for (const auto& root : foldersFrom(configured())) nodes.try_emplace(root);
        for (const auto& [path, item] : *library.index) {
            auto child = File(item.folder);
            if (hasParent) {
                const File file(path);
                if (!file.isAChildOf(parent) || file.getParentDirectory() == parent) continue;
                child = file.getParentDirectory();
                while (child.getParentDirectory() != parent) child = child.getParentDirectory();
            }
            auto& node = nodes[child.getFullPathName()];
            ++node.count;
            ++node.categories[item.category];
        }
        Array<var> rows;
        for (const auto& [path, node] : nodes) {
            auto categories = object({});
            for (const auto& [category, count] : node.categories)
                categories.getDynamicObject()->setProperty(category, count);
            rows.add(object({{"path", path}, {"name", File(path).getFileName()}, {"count", node.count}, {"categories", categories}}));
        }
        return object({{"folders", rows}});
    }
    if (method == "library.kits") return library.kits(p);
    if (method == "library.categories") {
        std::map<String, std::pair<int, StringArray>> categories;
        for (const auto& [path, item] : *library.index) {
            auto& [count, packs] = categories[item.category];
            ++count;
            packs.addIfNotAlreadyThere(item.pack);
        }
        Array<var> rows;
        for (auto& [category, data] : categories) {
            data.second.sort(true);
            rows.add(object({{"category", category}, {"count", data.first}, {"packs", toArray(data.second)}}));
        }
        return object({{"categories", rows}});
    }
    if (method == "library.search") {
        const int limit = p.hasProperty("limit") ? integerField(p, "limit", 1, 1000) : 100;
        const int offset = p.hasProperty("offset") ? integerField(p, "offset", 0, std::numeric_limits<int>::max()) : 0;
        const auto tokens = words(p["query"].toString());
        const auto category = p["category"].toString(), kind = p["kind"].toString(), key = canonicalKey(p["key"].toString());
        const auto folder = p["folder"].toString(), sort = p["sort"].toString();
        const bool recursive = !p.hasProperty("recursive") || boolField(p, "recursive");
        const bool validFolder = File::isAbsolutePath(folder);
        const File parent = validFolder ? File(folder) : File();
        const bool filterPack = p.hasProperty("pack");
        require(!filterPack || p["pack"].isString(), "pack must be a string");
        const auto pack = p["pack"].toString();
        require(kind.isEmpty() || kind == "oneshot" || kind == "loop" || kind == "midi", "Unknown sample kind");
        require(sort.isEmpty() || sort == "name" || sort == "pack" || sort == "bpm" || sort == "duration" || sort == "recent", "Unknown library sort");
        require(!p.hasProperty("key") || key.isNotEmpty(), "Invalid library key");
        const auto lower = p.hasProperty("bpmMin") ? numberField(p, "bpmMin", 0, 999) : 0;
        const auto upper = p.hasProperty("bpmMax") ? numberField(p, "bpmMax", lower, 999) : 999;
        const bool filterBpm = p.hasProperty("bpmMin") || p.hasProperty("bpmMax");
        const bool favorites = p.hasProperty("favorites") && boolField(p, "favorites");
        std::vector<const LibraryItem*> matches;
        for (const auto& [path, item] : *library.index) {
            if ((category.isNotEmpty() && category != item.category) || (kind.isNotEmpty() && kind != item.kind)
                || (filterPack && !item.pack.equalsIgnoreCase(pack))
                || (key.isNotEmpty() && key != item.key)
                || (filterBpm && (item.bpm <= 0 || item.bpm < lower || item.bpm > upper))
                || (folder.isNotEmpty() && (!validFolder || (recursive ? !File(path).isAChildOf(parent) : File(path).getParentDirectory() != parent)))) continue;
            const auto flags = library.annotations.getDynamicObject()->getProperty(Identifier(path));
            if (favorites && !(bool)flags["favorite"]) continue;
            if (!tokens.isEmpty()) {
                const auto search = item.filename + " " + item.pack + " " + item.category + " " + JSON::toString(flags["tags"], true);
                if (std::any_of(tokens.begin(), tokens.end(), [&](const auto& token) { return !search.containsIgnoreCase(token); })) continue;
            }
            matches.push_back(&item);
        }
        const auto first = std::min(matches.size(), (size_t)offset);
        const auto last = std::min(matches.size(), first + (size_t)limit);
        std::partial_sort(matches.begin(), matches.begin() + last, matches.end(), [&](const auto* a, const auto* b) {
            if (sort == "pack" && a->pack != b->pack) return a->pack.compareIgnoreCase(b->pack) < 0;
            if (sort == "bpm" && a->bpm != b->bpm) return a->bpm > 0 && (b->bpm == 0 || a->bpm < b->bpm);
            if (sort == "duration" && a->durationSeconds != b->durationSeconds) return a->durationSeconds < b->durationSeconds;
            if (sort == "recent" && a->modified != b->modified) return a->modified > b->modified;
            const int order = a->filename.compareNatural(b->filename, false);
            return order != 0 ? order < 0 : a->path < b->path;
        });
        Array<var> items;
        for (auto i = first; i < last; ++i) items.add(library.item(*matches[i]));
        return object({{"total", (int)matches.size()}, {"items", items}});
    }
    if (method == "library.preview" && !boolField(p, "on")) {
        if (takePreviewState.hasProperty("path")) stopTakePreview();
        return object({{"active", false}, {"durationSeconds", 0.0}});
    }
    const auto path = stringField(p, "path");
    require(File::isAbsolutePath(path), "Use an absolute library path");
    const File source(path);
    const auto found = library.index->find(source.getFullPathName());
    require(found != library.index->end(), "Sample is not in the library index");
    if (method == "library.favorite" || method == "library.tag") {
        const Identifier id(found->first);
        auto replacement = library.annotations.clone();
        auto flags = replacement.getDynamicObject()->getProperty(id);
        if (!flags.isObject()) flags = object({});
        if (method == "library.favorite") flags.getDynamicObject()->setProperty("favorite", boolField(p, "favorite"));
        else {
            const auto* tags = p["tags"].getArray();
            require(tags && tags->size() <= 64, "tags must be an array of up to 64 strings");
            StringArray unique;
            for (const auto& tag : *tags) {
                require(tag.isString() && tag.toString().trim().isNotEmpty() && tag.toString().length() <= 80, "Invalid library tag");
                unique.addIfNotAlreadyThere(tag.toString().trim(), true);
            }
            flags.getDynamicObject()->setProperty("tags", toArray(unique));
        }
        replacement.getDynamicObject()->setProperty(id, flags);
        require(library.directory.getChildFile("annotations.json").replaceWithText(JSON::toString(replacement)),
            "Could not save the sample annotations");
        library.annotations = std::move(replacement);
        return library.item(found->second);
    }
    require(method == "library.preview", "Unknown sample library command");
    auto& devices = engine.getDeviceManager().deviceManager;
    require(devices.getCurrentAudioDevice() != nullptr, "No audio output device for library preview");
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader = found->second.kind == "midi" ? midiPreview(source)
        : std::unique_ptr<AudioFormatReader>(formats.createReaderFor(source));
    require(reader && reader->sampleRate > 0, "Library audio is unavailable");
    const auto gainDb = p.hasProperty("gainDb") ? numberField(p, "gainDb", -100, 12) : -12;
    const auto& item = found->second;
    const bool sync = p.hasProperty("syncToTempo") && boolField(p, "syncToTempo") && item.kind == "loop" && item.bpm > 0;
    if (sync) {
        const auto bpm = edit->tempoSequence.getBpmAt(edit->getTransport().getPosition());
        const auto frames = reader->lengthInSamples;
        require(frames > 0 && frames <= reader->sampleRate * 60 && frames <= 6'000'000 && reader->numChannels <= 2,
            "Tempo-synced preview supports mono or stereo loops up to 60 seconds");
        AudioBuffer<float> input((int)reader->numChannels, (int)frames);
        require(reader->read(&input, 0, input.getNumSamples(), 0, true, true), "Could not read loop preview audio");
        pitch::RenderOptions options;
        options.engine = "signalsmith";
        options.timeRatio = item.bpm / bpm;
        if (std::abs(options.timeRatio - 1.0) > 1e-6) {
            auto output = pitch::render(input, reader->sampleRate, options);
            reader = std::make_unique<PreviewBufferReader>(std::move(output.audio), reader->sampleRate);
        }
    }
    const auto rate = reader->sampleRate;
    const double duration = reader->lengthInSamples / rate;
    stopTakePreview();
    if (!takePreviewThread.isThreadRunning()) takePreviewThread.startThread();
    takePreviewSource = std::make_unique<AudioFormatReaderSource>(reader.release(), true);
    takePreview.setSource(takePreviewSource.get(), 16384, &takePreviewThread, rate, 2);
    takePreview.setGain(Decibels::decibelsToGain((float)gainDb));
    takePreviewPlayer.setSource(&takePreview);
    devices.addAudioCallback(&takePreviewPlayer);
    takePreviewState = object({{"path", found->first}, {"durationSeconds", duration}, {"active", true}, {"synced", sync}});
    takePreview.start();
    return takePreviewState;
}
}
