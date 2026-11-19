// Implementation compiled by ProjectRecovery.cpp, alongside the project lock.
#include "ProjectCopies.h"
#include "Commands.h"
#include "Timeline.h"
#include <filesystem>

namespace afm::projectHub {
using namespace juce;

static File canonicalFile(const File& file) {
    std::error_code error;
    const auto path = std::filesystem::weakly_canonical(
        std::filesystem::path(file.getFullPathName().toWideCharPointer()), error);
    if (error) return file;
    const auto utf8 = path.u8string();
    return File(String::fromUTF8(reinterpret_cast<const char*>(utf8.data()), (int)utf8.size()));
}

File manifestAt(const File& path) {
    return canonicalFile(path.isDirectory() ? path.getChildFile("project.aimusic") : path);
}

File absolutePath(const var& p, const char* field) {
    const auto path = stringField(p, field);
    require(File::isAbsolutePath(path), String(field) + " must be an absolute path");
    return canonicalFile(File(path));
}

String lockName(const File& folder) {
    return "AIForMusic-project-" + String::toHexString(canonicalFile(folder).getFullPathName().toLowerCase().hashCode64());
}

var readManifest(const File& file) {
    require(file.existsAsFile(), "Project manifest is missing");
    const auto data = JSON::parse(file);
    require(data["format"].toString() == "ai-for-music-project" && (int)data["schemaVersion"] == 1,
        "Unsupported project format");
    require(data["editFile"].toString() == "session.tracktionedit", "Invalid edit file reference");
    stringField(data, "id");
    return data;
}

ValueTree readEdit(const File& file) {
    const auto xml = XmlDocument::parse(file);
    require(xml && xml->hasTagName(te::IDs::EDIT.toString()), "Missing or invalid session file");
    return ValueTree::fromXml(*xml);
}

void writeJson(const File& file, const var& data) {
    require(file.getParentDirectory().createDirectory().wasOk(), "Cannot create " + file.getParentDirectory().getFullPathName());
    TemporaryFile temp(file);
    require(temp.getFile().replaceWithText(JSON::toString(data, false))
        && temp.overwriteTargetFileWithTemporary(), "Cannot write " + file.getFullPathName());
}

namespace {
File recentFile(const File& workspace) { return workspace.getChildFile(".runtime/recent.txt"); }
File foldersFile(const File& workspace) { return workspace.getChildFile(".runtime/project-folders.json"); }
File trashRoot(const File& workspace) { return workspace.getChildFile(".runtime/ProjectTrash"); }

var entry(const File& manifest) {
    return object({{"path", manifest.getFullPathName()}, {"name", manifest.getParentDirectory().getFileName()},
        {"lastOpenedAt", int64(0)}, {"pinned", false}, {"starred", false}, {"tags", Array<var>{}},
        {"lastOpenResult", var()}, {"error", var()}});
}

Array<var> recent(const File& workspace) {
    const auto contents = recentFile(workspace).loadFileAsString().trim();
    const auto decoded = JSON::parse(contents);
    if (auto* entries = decoded.getArray()) return *entries;
    if (File::isAbsolutePath(contents)) return {entry(manifestAt(File(contents)))};
    return {};
}

int findEntry(const Array<var>& entries, const File& path) {
    for (int i = 0; i < entries.size(); ++i) {
        const auto saved = entries[i]["path"].toString();
        if (File::isAbsolutePath(saved) && File(saved) == path) return i;
    }
    return -1;
}

void persistRecent(const File& workspace, Array<var> entries) {
    while (entries.size() > 50) {
        int i = entries.size() - 1;
        while (i > 0 && (bool)entries[i]["pinned"]) --i;
        entries.remove(i);
    }
    writeJson(recentFile(workspace), entries);
}

void setField(var& row, const Identifier& field, var value) {
    row.getDynamicObject()->setProperty(field, std::move(value));
}

File sessionFile(const File& manifest) { return manifest.getSiblingFile("session.tracktionedit"); }

var defaultKey(const ValueTree& state) {
    const auto key = state.getChildWithName("AFM_MIDI_EDITOR");
    return object({{"root", (int)key.getProperty("root", 0)}, {"mode", key.getProperty("mode", "off")}});
}

static constexpr int previewTracks = 64;
static constexpr int previewClips = 128;

var makeMetadata(const ValueTree& state, const File& manifest, const te::Edit* live) {
    const auto conductor = state.getChildWithName(te::IDs::TEMPOSEQUENCE);
    const auto tempo = conductor.getChildWithName(te::IDs::TEMPO);
    const auto signature = conductor.getChildWithName(te::IDs::TIMESIG);
    const double bpm = live ? live->tempoSequence.getTempo(0)->getBpm() : (double)tempo.getProperty(te::IDs::bpm, 120.0);
    double seconds = 0;
    int trackCount = 0;
    Array<var> cover;
    const auto visit = [&](const auto& scan, const ValueTree& node) -> void {
        if (node.hasType(te::IDs::TRACK)) {
            ++trackCount;
            Array<var> clips;
            for (const auto& clip : node) if (te::Clip::isClipState(clip)) {
                const auto start = (double)clip.getProperty(te::IDs::start, 0.0);
                const auto end = start + (double)clip.getProperty(te::IDs::length, 0.0);
                seconds = jmax(seconds, end);
                if (cover.size() < previewTracks && clips.size() < previewClips)
                    clips.add(object({{"startSeconds", start}, {"endSeconds", end}}));
            }
            if (cover.size() < previewTracks)
                cover.add(object({{"colour", "#" + Colour::fromString(node.getProperty(te::IDs::colour, "ff7c9cbf").toString()).toDisplayString(false).toLowerCase()}, {"clips", clips}}));
        }
        for (const auto& child : node) if (child.hasType(te::IDs::TRACK) || child.hasType(te::IDs::FOLDERTRACK)) scan(scan, child);
    };
    visit(visit, state);
    if (live) seconds = live->getLength().inSeconds();
    double beats = seconds * bpm / 60.0;
    if (live) {
        auto at = te::TimePosition::fromSeconds(seconds);
        beats = live->tempoSequence.toBeats(at).inBeats();
    } else {
        // Older edits have no sidecar. Integrate the saved tempo curve over each span.
        std::vector<TempoPoint> tempos;
        std::vector<MeterPoint> meters;
        for (const auto& point : conductor) {
            const auto at = (double)point[te::IDs::startBeat];
            if (point.hasType(te::IDs::TEMPO)) {
                const double endpoint = point["AFM_RAMP_END_BPM"];
                tempos.push_back({at, (double)point[te::IDs::bpm], (float)point[te::IDs::curve],
                    endpoint > 0.0 ? std::optional<double>(endpoint) : std::nullopt});
            } else if (point.hasType(te::IDs::TIMESIG))
                meters.push_back({at, (int)point[te::IDs::numerator], (int)point[te::IDs::denominator], (bool)point[te::IDs::triplets]});
        }
        if (!tempos.empty() && !meters.empty())
            beats = makeTempoSequence(tempos, meters).toBeats(te::TimePosition::fromSeconds(seconds)).inBeats();
    }
    return object({{"bpm", bpm}, {"key", defaultKey(state)},
        {"timeSig", object({{"numerator", (int)signature.getProperty(te::IDs::numerator, 4)},
            {"denominator", (int)signature.getProperty(te::IDs::denominator, 4)}})},
        {"sampleRate", (int)state.getProperty("AFM_PROJECT_SAMPLE_RATE", 48000)}, {"lengthSeconds", seconds},
        {"lengthBeats", beats}, {"trackCount", trackCount}, {"modifiedAt", sessionFile(manifest).getLastModificationTime().toMilliseconds()},
        {"hostVersion", JUCEApplication::getInstance()->getApplicationVersion()}, {"cover", cover}});
}

bool recoverable(const File& manifest) {
    const auto snapshot = manifest.getSiblingFile(".autosave/recovery.tracktionedit");
    return snapshot.existsAsFile() && snapshot.getLastModificationTime() > sessionFile(manifest).getLastModificationTime();
}

void portableInternalReferences(const File& snapshot, const File& folder) {
    if (!snapshot.existsAsFile() || snapshot.isSymbolicLink()) return;
    auto state = readEdit(snapshot);
    bool changed = false;
    for (auto& reference : mediaReferences(state, folder)) {
        if (!File::isAbsolutePath(reference.state[reference.property].toString()) || !reference.file.isAChildOf(folder)) continue;
        setReference(reference, reference.file, folder);
        changed = true;
    }
    if (!changed) return;
    const auto modified = snapshot.getLastModificationTime();
    TemporaryFile pending(snapshot);
    const auto xml = state.createXml();
    require(xml && xml->writeTo(pending.getFile()) && pending.overwriteTargetFileWithTemporary(),
        "Cannot preserve project media paths for rename");
    snapshot.setLastModificationTime(modified);
}

var projectsList(const File& workspace, const var& p) {
    const auto scope = p.hasProperty("scope") ? stringField(p, "scope") : String("recent");
    require(scope == "recent" || scope == "all", "scope must be recent or all");
    auto entries = recent(workspace);
    StringArray folders{workspace.getChildFile("Projects").getFullPathName()};
    const auto saved = JSON::parse(foldersFile(workspace));
    if (auto* list = saved.getArray()) for (const auto& f : *list) folders.addIfNotAlreadyThere(f.toString());
    if (scope == "all") for (const auto& folder : folders) if (File::isAbsolutePath(folder)) {
        for (const auto& found : RangedDirectoryIterator(File(folder), true, "*.aimusic", File::findFiles, File::FollowSymlinks::no)) {
            const auto path = manifestAt(found.getFile());
            if (path.isAChildOf(trashRoot(workspace)) || path.isAChildOf(workspace.getChildFile(".runtime"))) continue;
            if (findEntry(entries, path) < 0) entries.add(entry(path));
        }
    }
    const auto query = p["query"].toString().trim();
    const auto tag = p["tag"].toString();
    std::vector<var> cards;
    for (auto row : entries) {
        const auto path = row["path"].toString();
        if (!row.isObject() || !File::isAbsolutePath(path)) continue;
        StringArray tags;
        if (auto* labels = row["tags"].getArray()) for (const auto& label : *labels) tags.add(label.toString());
        if (tag.isNotEmpty() && !tags.contains(tag, true)) continue;
        if (query.isNotEmpty() && !row["name"].toString().containsIgnoreCase(query) && !tags.joinIntoString(" ").containsIgnoreCase(query)) continue;
        const File manifest(path);
        const bool present = manifest.existsAsFile();
        setField(row, "status", present ? (row["lastOpenResult"].toString() == "failed" ? "failed" : "ok") : "missing");
        setField(row, "recoverable", present && recoverable(manifest));
        setField(row, "metadata", present ? metadata(manifest) : var());
        cards.push_back(row);
    }
    const auto sort = p.hasProperty("sort") ? stringField(p, "sort") : String(scope == "all" ? "modified" : "recent");
    require(sort == "recent" || sort == "modified" || sort == "name" || sort == "bpm", "Unknown project sort");
    std::stable_sort(cards.begin(), cards.end(), [&](const var& a, const var& b) {
        if ((bool)a["pinned"] != (bool)b["pinned"]) return (bool)a["pinned"];
        if (sort == "name") return a["name"].toString().compareIgnoreCase(b["name"].toString()) < 0;
        if (sort == "bpm") return (double)a["metadata"]["bpm"] < (double)b["metadata"]["bpm"];
        if (sort == "modified") return (int64)a["metadata"]["modifiedAt"] > (int64)b["metadata"]["modifiedAt"];
        return (int64)a["lastOpenedAt"] > (int64)b["lastOpenedAt"];
    });
    Array<var> result;
    for (auto& card : cards) result.add(std::move(card));
    Array<var> paths;
    for (const auto& folder : folders) paths.add(folder);
    return object({{"projects", result}, {"folders", paths}});
}
}

File lastProject(const File& workspace) {
    int64 last = -1;
    File result;
    for (const auto& row : recent(workspace)) {
        const auto path = row["path"].toString();
        const auto at = (int64)row["lastOpenedAt"];
        if (File::isAbsolutePath(path) && at > last) {
            result = File(path);
            last = at;
        }
    }
    return result;
}

void recordOpen(const File& workspace, const File& manifest, const String& error) {
    auto entries = recent(workspace);
    const auto index = findEntry(entries, manifest);
    auto row = index < 0 ? entry(manifest) : entries.removeAndReturn(index);
    if (error.isEmpty()) setField(row, "lastOpenedAt", Time::currentTimeMillis());
    setField(row, "lastOpenResult", error.isEmpty() ? "ok" : "failed");
    setField(row, "error", error.isEmpty() ? var() : var(error));
    entries.insert(0, row);
    persistRecent(workspace, std::move(entries));
}

void writeMetadata(const File& manifest, const te::Edit& edit) {
    writeJson(manifest.getSiblingFile("project-meta.json"), makeMetadata(edit.state, manifest, &edit));
}

var metadata(const File& manifest) {
    const auto sidecar = manifest.getSiblingFile("project-meta.json");
    const auto saved = JSON::parse(sidecar);
    if (saved.isObject()) return saved;
    try {
        readManifest(manifest);
        const auto state = readEdit(sessionFile(manifest));
        const auto data = makeMetadata(state, manifest, nullptr);
        InterProcessLock lock(lockName(manifest.getParentDirectory()));
        if (lock.enter(0)) {
            if (sidecar.existsAsFile()) return JSON::parse(sidecar);
            if (sessionFile(manifest).getLastModificationTime().toMilliseconds() == (int64)data["modifiedAt"])
                try { writeJson(sidecar, data); } catch (const std::exception&) { /* Read-only projects can still be listed. */ }
        }
        return data;
    } catch (const std::exception&) { return {}; }
}

bool handles(const String& method) {
    return method.startsWith("projects.") || method == "project.reveal" || method == "project.rename"
        || method == "project.trash" || method == "project.restore_trash";
}

var command(Session& session, const String& method, const var& p) {
    const auto& workspace = session.root;
    if (method == "projects.list") return projectsList(workspace, p);
    if (method == "projects.folders_set") {
        require(p["folders"].isArray(), "folders must be an array");
        Array<var> folders;
        for (const auto& value : *p["folders"].getArray()) {
            const auto folder = absolutePath(object({{"path", value}}), "path");
            require(folder.isDirectory(), "Project folder does not exist");
            folders.addIfNotAlreadyThere(folder.getFullPathName());
        }
        writeJson(foldersFile(workspace), folders);
        return folders;
    }
    const auto trash = trashRoot(workspace);
    if (method == "projects.trash_list" || method == "projects.trash_empty") {
        Array<var> rows;
        for (const auto& item : RangedDirectoryIterator(trash, false, "*", File::findDirectories, File::FollowSymlinks::no)) {
            const auto container = item.getFile();
            const auto info = JSON::parse(container.getChildFile("trash.json"));
            if (!info.isObject()) continue;
            if (method == "projects.trash_empty") {
                const auto buried = container.getChildFile("project");
                InterProcessLock lock(lockName(buried));
                require(lock.enter(0) && container.deleteRecursively(false), "Cannot empty project trash");
            } else rows.add(info);
        }
        return rows;
    }
    if (method == "project.restore_trash") {
        const auto id = stringField(p, "id");
        require(id.length() == 32 && id.containsOnly("0123456789abcdef"), "Invalid trash id");
        const auto container = trash.getChildFile(id);
        const auto info = JSON::parse(container.getChildFile("trash.json"));
        require(info["id"].toString() == id, "Trash entry not found");
        const auto original = absolutePath(info, "path");
        const auto folder = original.getParentDirectory();
        const auto buried = container.getChildFile("project");
        InterProcessLock source(lockName(buried)), destination(lockName(folder));
        require(source.enter(0) && destination.enter(0), "Project is open");
        require(!folder.exists() && folder.getParentDirectory().createDirectory().wasOk()
            && buried.moveFileTo(folder), "Cannot restore project to its original location");
        container.getChildFile("trash.json").deleteFile();
        container.deleteFile();
        return object({{"path", original.getFullPathName()}});
    }
    const auto path = manifestAt(absolutePath(p, "path"));
    auto entries = recent(workspace);
    const auto index = findEntry(entries, path);
    if (method == "projects.forget") {
        if (index >= 0) { entries.remove(index); persistRecent(workspace, entries); }
        return true;
    }
    if (method == "projects.pin" || method == "projects.star" || method == "projects.tag") {
        require(index >= 0 || path.existsAsFile(), "Project not found");
        auto row = index < 0 ? entry(path) : entries[index];
        if (method == "projects.tag") {
            require(p["tags"].isArray() && p["tags"].size() <= 32, "tags must be an array of up to 32 labels");
            Array<var> tags;
            for (const auto& label : *p["tags"].getArray()) {
                require(label.isString() && label.toString().trim().isNotEmpty() && label.toString().length() <= 64, "Invalid project tag");
                tags.addIfNotAlreadyThere(label.toString().trim());
            }
            setField(row, "tags", tags);
        } else {
            const auto* field = method == "projects.pin" ? "pinned" : "starred";
            setField(row, field, boolField(p, field));
        }
        if (index < 0) entries.add(row);
        persistRecent(workspace, entries);
        return row;
    }
    readManifest(path);
    if (method == "project.reveal") { path.revealToUser(); return true; }
    const auto folder = path.getParentDirectory();
    require(folder != session.projectFolder && !session.projectFolder.isAChildOf(folder) && !folder.isAChildOf(trash), "Cannot move an open or trashed project");
    InterProcessLock source(lockName(folder));
    require(source.enter(0), "This project is already open in another host");
    if (method == "project.rename") {
        const auto name = projectName(p);
        const auto target = folder.getSiblingFile(name);
        if (target == folder) return object({{"path", path.getFullPathName()}});
        InterProcessLock destination(lockName(target));
        require(destination.enter(0) && !target.exists(), "Cannot rename project folder");
        portableInternalReferences(sessionFile(path), folder);
        for (const auto* history : {".versions", ".autosave"})
            for (const auto& version : RangedDirectoryIterator(folder.getChildFile(history), false, "*.tracktionedit",
                    File::findFiles, File::FollowSymlinks::no))
                portableInternalReferences(version.getFile(), folder);
        require(folder.moveFileTo(target), "Cannot rename project folder");
        const auto moved = target.getChildFile(path.getFileName());
        if (index >= 0) {
            setField(entries.getReference(index), "path", moved.getFullPathName());
            setField(entries.getReference(index), "name", name);
            try { persistRecent(workspace, entries); }
            catch (...) {
                require(target.moveFileTo(folder), "Could not roll back rename. Project is at " + target.getFullPathName());
                throw;
            }
        }
        return object({{"path", moved.getFullPathName()}});
    }
    require(method == "project.trash", "Unknown project library command");
    const auto id = Uuid().toString();
    const auto container = trash.getChildFile(id);
    require(!trash.isAChildOf(folder), "Cannot move a parent of the workspace to trash");
    const auto info = object({{"id", id}, {"path", path.getFullPathName()}, {"name", folder.getFileName()}, {"trashedAt", Time::currentTimeMillis()}});
    const auto record = container.getChildFile("trash.json");
    try {
        writeJson(record, info);
        require(folder.moveFileTo(container.getChildFile("project")), "Cannot move project to trash");
    } catch (...) {
        record.deleteFile();
        container.deleteFile();
        throw;
    }
    return info;
}

} // namespace afm::projectHub
