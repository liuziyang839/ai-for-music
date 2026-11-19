// Version, media and archive commands compiled with Autosave.cpp.
#include "ProjectHistory.h"
#include <juce_cryptography/juce_cryptography.h>

namespace afm {
using namespace juce;
using namespace projectHub;

namespace {
var mediaReport(const std::vector<MediaReference>& references, const File& folder) {
    Array<var> result;
    std::map<File, int> counts;
    for (const auto& reference : references) ++counts[reference.file];
    for (const auto& [file, count] : counts) {
        const bool present = file.existsAsFile();
        result.add(object({{"path", file.getFullPathName()}, {"name", file.getFileName()},
            {"status", present ? (file.isAChildOf(folder) ? "internal" : "external") : "missing"},
            {"bytes", present ? var(file.getSize()) : var()}, {"references", count}}));
    }
    return result;
}

String checksum(const File& file) {
    auto stream = file.createInputStream();
    require(stream != nullptr, "Cannot read " + file.getFullPathName());
    return SHA256(*stream).toHexString();
}

bool safeArchiveName(const String& name) {
    if (name.isEmpty() || name.length() > 512 || name.startsWithChar('/') || name.contains("//") || name.containsAnyOf("\\:*?\"<>|") || name.endsWithChar('/'))
        return false;
    const auto parts = StringArray::fromTokens(name, "/", "");
    for (const auto& part : parts) {
        if (part.isEmpty() || part == "." || part == ".." || part.trim() != part || part.endsWithChar('.')) return false;
        try { projectName(object({{"name", part}})); }
        catch (const std::exception&) { return false; }
    }
    return true;
}

constexpr int64 zipSizeLimit = 0xffffffffLL - 1024 * 1024;
constexpr int maxArchiveEntries = 10000;
constexpr auto archiveManifest = "archive-manifest.json";

var archiveExport(const File& destination, const File& project, te::Edit& edit, bool includeMedia) {
    require(destination.hasFileExtension("zip") && !destination.exists(), "Choose an unused .zip output path");
    const auto parent = destination.getParentDirectory();
    require(parent.createDirectory().wasOk(), "Cannot create archive destination");
    const auto staging = parent.getChildFile(".afm-archive-" + Uuid().toString());
    require(staging.createDirectory().wasOk(), "Cannot stage archive");
    const ScopeGuard cleanup([&] { staging.deleteRecursively(false); });
    auto state = edit.state.createCopy();
    copyMedia(project, staging, state, true, includeMedia, &edit);
    writeProject(staging, Uuid().toString(), state);
    auto files = staging.findChildFiles(File::findFiles, true, "*", File::FollowSymlinks::no);
    require(files.size() < maxArchiveEntries, "Project has too many archive files");
    Array<var> index;
    int64 bytes = 0;
    ZipFile::Builder zip;
    for (const auto& file : files) {
        const auto name = file.getRelativePathFrom(staging).replaceCharacter('\\', '/');
        require(safeArchiveName(name), "Unsupported archive path: " + name);
        const auto size = file.getSize();
        require(size >= 0 && size < zipSizeLimit - bytes, "Project exceeds the ZIP32 archive size limit");
        bytes += size;
        index.add(object({{"path", name}, {"bytes", size}, {"sha256", checksum(file)}}));
        zip.addFile(file, 0, name);
    }
    const auto manifest = staging.getChildFile(archiveManifest);
    writeJson(manifest, object({{"format", "ai-for-music-archive"}, {"version", 1}, {"includeMedia", includeMedia}, {"files", index}}));
    zip.addFile(manifest, 0, archiveManifest);
    const auto free = parent.getBytesFreeOnVolume();
    require(free < 0 || free >= bytes + 1024 * 1024, "Not enough space for project archive");
    TemporaryFile temporary(destination);
    {
        auto output = temporary.getFile().createOutputStream();
        require(output && zip.writeToStream(*output, nullptr), "Could not write archive");
        output->flush();
        require(output->getStatus().wasOk(), "Could not flush archive");
    }
    require(!destination.exists() && temporary.overwriteTargetFileWithTemporary(), "Cannot publish project archive");
    return object({{"path", destination.getFullPathName()}, {"files", index.size()}, {"bytes", destination.getSize()}});
}

void extractChecked(ZipFile& zip, int index, const File& path, int64 size) {
    require(path.getParentDirectory().createDirectory().wasOk(), "Cannot create archive directory");
    auto reader = std::unique_ptr<InputStream>(zip.createStreamForEntry(index));
    auto writer = path.createOutputStream();
    require(reader && writer && writer->writeFromInputStream(*reader, size) == size
        && reader->readByte() == 0 && reader->isExhausted(), "Incomplete or oversized archive entry");
    writer->flush();
    require(writer->getStatus().wasOk() && path.getSize() == size, "Cannot write archive entry");
}

var archiveImport(const File& source, const File& destination) {
    require(source.existsAsFile(), "Archive file not found");
    ZipFile zip(source);
    require(zip.getNumEntries() > 0 && zip.getNumEntries() <= maxArchiveEntries, "Invalid archive file count");
    int manifestIndex = -1;
    int64 bytes = 0;
    StringArray seen;
    for (int i = 0; i < zip.getNumEntries(); ++i) {
        const auto* entry = zip.getEntry(i);
        require(entry && !entry->isSymbolicLink && safeArchiveName(entry->filename) && !seen.contains(entry->filename, true),
            "Unsafe or duplicate archive entry");
        seen.add(entry->filename);
        require(entry->uncompressedSize >= 0 && entry->uncompressedSize < zipSizeLimit - bytes, "Archive exceeds size limit");
        bytes += entry->uncompressedSize;
        if (entry->filename == archiveManifest) manifestIndex = i;
    }
    require(manifestIndex >= 0 && zip.getEntry(manifestIndex)->uncompressedSize <= 4 * 1024 * 1024, "Invalid archive manifest");
    Stage stage(destination);
    const auto free = stage.folder.getBytesFreeOnVolume();
    require(free < 0 || free >= bytes, "Not enough space to extract archive");
    const auto indexFile = stage.folder.getChildFile(archiveManifest);
    extractChecked(zip, manifestIndex, indexFile, zip.getEntry(manifestIndex)->uncompressedSize);
    const auto manifest = JSON::parse(indexFile);
    require(manifest["format"].toString() == "ai-for-music-archive" && (int)manifest["version"] == 1
        && manifest["files"].isArray() && manifest["files"].size() == zip.getNumEntries() - 1, "Invalid archive manifest");
    seen.clear();
    for (const auto& file : *manifest["files"].getArray()) {
        const auto name = stringField(file, "path");
        const auto i = zip.getIndexOfFileName(name, false);
        require(i >= 0 && i != manifestIndex && !seen.contains(name, true) && (int64)file["bytes"] == zip.getEntry(i)->uncompressedSize,
            "Archive entry is missing, duplicated, or has the wrong size");
        seen.add(name);
        const auto path = stage.folder.getChildFile(name);
        require(path.isAChildOf(stage.folder), "Archive path escapes project directory");
        extractChecked(zip, i, path, (int64)file["bytes"]);
        require(checksum(path) == file["sha256"].toString(), "SHA-256 mismatch for " + name);
    }
    indexFile.deleteFile();
    readManifest(stage.folder.getChildFile("project.aimusic"));
    const auto state = readEdit(stage.folder.getChildFile("session.tracktionedit"));
    if ((bool)manifest["includeMedia"])
        for (const auto& asset : mediaReferences(state, stage.folder)) {
            require(asset.file.isAChildOf(stage.folder) && asset.file.existsAsFile()
                && seen.contains(asset.file.getRelativePathFrom(stage.folder).replaceCharacter('\\', '/'), true),
                "Archive is missing referenced media");
        }
    stage.publish();
    return object({{"path", destination.getChildFile("project.aimusic").getFullPathName()}, {"files", seen.size()}});
}
}

var Session::executeProjectStorage(const String& method, const var& p) {
    if (method == "project.versions" || method == "project.version_open" || method == "project.version_restore") {
        const auto path = p.hasProperty("path") ? manifestAt(absolutePath(p, "path")) : projectManifest;
        if (path == File() && method == "project.versions") return Array<var>{};
        require(path.existsAsFile(), "Project manifest is missing");
        const auto folder = path.getParentDirectory();
        const bool current = folder == projectFolder && !isScratch();
        InterProcessLock lock(lockName(folder));
        if (method != "project.versions") require(current || lock.enter(0), "Project is open in another host");
        readManifest(path);
        if (current && recovery) recovery->wait();
        if (method == "project.versions") {
            Array<var> versions;
            const auto files = versionFiles(folder);
            for (const auto& file : files) versions.add(versionInfo(file, file.getFileName().startsWith("auto-") ? "auto" : "manual"));
            for (const auto* name : {"recovery", "offered"}) {
                const auto legacy = folder.getChildFile(".autosave").getChildFile(String(name) + ".tracktionedit");
                if (legacy.existsAsFile() && std::none_of(files.begin(), files.end(), [&](const File& file) {
                    return file.getLastModificationTime() == legacy.getLastModificationTime() && file.getSize() == legacy.getSize();
                })) versions.add(versionInfo(legacy, "auto"));
            }
            return versions;
        }
        const auto version = selectVersion(folder, stringField(p, "id"));
        auto state = readEdit(version);
        resolveUnsaved(p);
        if (method == "project.version_open") {
            const auto location = p.hasProperty("location") ? absolutePath(p, "location") : root.getChildFile("Projects");
            const auto target = creationFolder(location, p);
            require(!target.isAChildOf(folder), "Choose a destination outside the source project");
            Stage stage(target);
            copyMedia(folder, stage.folder, state, false, true);
            writeProject(stage.folder, Uuid().toString(), state);
            stage.publish();
            openProject(target.getChildFile("project.aimusic"), object({{"unsaved", "discard"}}));
        } else {
            const auto target = path.getSiblingFile("session.tracktionedit");
            auto previous = folder.getChildFile(".versions").getNonexistentChildFile(".restore-", ".tmp", false);
            checkedCopy(target, previous);
            const ScopeGuard cleanup([&] { previous.deleteFile(); });
            saveVersion(folder, previous, false, autosaveVersions);
            try {
                const auto selected = state.createXml();
                TemporaryFile pending(target);
                require(selected && selected->writeTo(pending.getFile()) && pending.overwriteTargetFileWithTemporary(), "Cannot restore project version");
                lock.exit();
                openProject(path, object({{"unsaved", "discard"}}));
                save();
            } catch (...) {
                if (!current && projectManifest != path)
                    require(lock.enter(0), "Version was published and is now open in another host");
                checkedCopy(previous, target);
                if (projectManifest == path) openProject(path, object({{"unsaved", "discard"}}));
                throw;
            }
        }
        return snapshot();
    }
    if (method == "project.archive_import") {
        const auto source = absolutePath(p, "zip");
        const auto destination = absolutePath(p, "location");
        require(destination != projectFolder && !destination.isAChildOf(projectFolder) && !projectFolder.isAChildOf(destination),
            "Choose a destination outside the current project");
        return archiveImport(source, destination);
    }
    if (method == "project.archive_export") {
        require(!edit->getTransport().isRecording(), "Stop recording before exporting a project archive");
        captureNativeParameterState(true);
        edit->flushState();
        return archiveExport(absolutePath(p, "path"), projectFolder, *edit, boolField(p, "includeMedia"));
    }
    const auto references = mediaReferences(edit->state, projectFolder, edit.get());
    if (method == "project.media_report") return mediaReport(references, projectFolder);
    require(method == "project.collect" || method == "project.relink" || method == "project.relink_search",
        "Unknown project command: " + method);
    require(!edit->getTransport().isRecording(), "Stop recording before changing project media");
    std::map<File, File> replacements;
    std::vector<File> copies;
    ScopeGuard rollback([&] { for (const auto& copy : copies) copy.deleteFile(); });
    if (method == "project.collect") {
        std::set<File> selected;
        const bool all = !p.hasProperty("paths");
        if (!all) {
            require(p["paths"].isArray(), "paths must contain absolute media paths");
            for (const auto& path : *p["paths"].getArray()) selected.insert(absolutePath(object({{"path", path}}), "path"));
        }
        const auto assets = projectFolder.getChildFile("Assets");
        for (const auto& reference : references) if (!reference.file.isAChildOf(projectFolder)
            && (all || selected.contains(reference.file)) && !replacements.contains(reference.file)) {
            const auto& source = reference.file;
            if (all && !source.existsAsFile()) continue;
            const auto destination = assets.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension(), false);
            checkedCopy(source, destination);
            copies.push_back(destination);
            replacements.emplace(source, destination);
        }
    } else if (method == "project.relink") {
        const auto from = absolutePath(p, "from"), to = absolutePath(p, "to");
        require(to.existsAsFile(), "Replacement media does not exist");
        replacements.emplace(from, to);
    } else {
        const auto rootFolder = absolutePath(p, "folder");
        require(rootFolder.isDirectory(), "Search folder does not exist");
        const auto candidates = rootFolder.findChildFiles(File::findFiles, true, "*", File::FollowSymlinks::no);
        std::set<File> searched;
        for (const auto& reference : references) {
            if (reference.file.existsAsFile() || !searched.insert(reference.file).second) continue;
            Array<File> matches;
            const bool pitchSource = reference.property == Identifier("AFM_PITCH_SOURCE")
                || reference.state["AFM_PITCH_SOURCE"] == reference.state[reference.property];
            const auto hash = pitchSource ? reference.state["AFM_PITCH_SOURCE_SHA256"].toString() : String();
            const auto bytes = (int64)reference.state.getProperty(mediaSizeField(reference),
                pitchSource ? reference.state["AFM_PITCH_SOURCE_SIZE"] : var());
            for (const auto& candidate : candidates) {
                if (bytes > 0 && candidate.getSize() != bytes) continue;
                if (hash.isNotEmpty() ? checksum(candidate) == hash : candidate.getFileName().equalsIgnoreCase(reference.file.getFileName()))
                    matches.add(candidate);
            }
            if (matches.size() == 1) replacements.emplace(reference.file, matches.getFirst());
        }
    }
    int changed = 0;
    for (auto reference : references) if (auto replacement = replacements.find(reference.file); replacement != replacements.end()) {
        setReference(reference, replacement->second, projectFolder, &edit->getUndoManager());
        ++changed;
    }
    if (method == "project.relink") require(changed > 0, "Media reference not found");
    copies.clear(); // Keep collected assets available to redo.
    return object({{"changed", changed}, {"media", mediaReport(mediaReferences(edit->state, projectFolder, edit.get()), projectFolder)}});
}
} // namespace afm
