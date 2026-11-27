// Project publication and media references use the same path translation.
#pragma once
#include "ProjectHub.h"
#include "Commands.h"
#include <filesystem>

namespace afm::projectHub {
using namespace juce;

inline String projectName(const var& p) {
    const auto name = stringField(p, "name").trim();
    const auto stem = name.upToFirstOccurrenceOf(".", false, false).toUpperCase();
    const auto reserved = StringArray{"CON", "AUX", "NUL", "PRN", "COM1", "COM2", "COM3", "COM4",
        "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    require(name.isNotEmpty() && name.length() <= 120 && name != "." && name != ".."
        && name == File::createLegalFileName(name) && !name.endsWithChar('.') && !reserved.contains(stem),
        "Invalid project name");
    return name;
}

inline File creationFolder(const File& parent, const var& p) {
    if (p.hasProperty("name")) return parent.getChildFile(projectName(p));
    for (int n = 1; n < std::numeric_limits<int>::max(); ++n) {
        auto trial = parent.getChildFile(String::fromUTF8("未命名 ") + String(n));
        if (!trial.exists()) return trial;
    }
    throw std::runtime_error("No unused project name");
}

inline var manifestData(const String& id) {
    return object({{"format", "ai-for-music-project"}, {"schemaVersion", 1}, {"id", id},
        {"editFile", "session.tracktionedit"}, {"applicationVersion", "0.1.0"}});
}

struct Stage {
    explicit Stage(File destination)
        : target(std::move(destination)), folder(target.getSiblingFile(".afm-stage-" + Uuid().toString())),
          lock(lockName(target)) {
        require(lock.enter(0), "Destination project is open");
        require(!target.exists() || (target.isDirectory() && !target.isSymbolicLink()
            && target.getNumberOfChildFiles(File::findFilesAndDirectories) == 0), "Destination folder must be empty");
        require(folder.createDirectory().wasOk(), "Cannot prepare project staging directory");
    }
    ~Stage() { folder.deleteRecursively(false); }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    void publish() {
        const bool hadEmptyTarget = target.isDirectory();
        require(!target.exists() || (target.getNumberOfChildFiles(File::findFilesAndDirectories) == 0
            && target.deleteFile()), "Destination is no longer empty");
        std::error_code error;
        const std::filesystem::path from(folder.getFullPathName().toWideCharPointer()), to(target.getFullPathName().toWideCharPointer());
        // Windows refuses to rename a directory while any file inside is open. Freshly written files
        // are often held for a moment by antivirus or the search indexer, so retry for up to ~3 s.
        for (int attempt = 0; attempt < 30; ++attempt) {
            error.clear();
            std::filesystem::rename(from, to, error);
            if (!error) break;
            Thread::sleep(100);
        }
        if (error) {
            if (hadEmptyTarget) target.createDirectory();
            throw std::runtime_error("Cannot publish project directory");
        }
        // Keep the named project mutex through any immediate open or rollback.
        // The Windows mutex can be taken again by this message thread.
    }

    File target, folder;
    InterProcessLock lock;
};

struct MediaReference {
    ValueTree state;
    Identifier property;
    File file;
};

inline std::vector<MediaReference> mediaReferences(ValueTree state, const File& folder, te::Edit* edit = nullptr) {
    std::vector<MediaReference> references;
    const auto visit = [&](const auto& scan, ValueTree node) -> void {
        const bool audioSource = te::Clip::isClipState(node) || node.hasType("AFM_TAKE")
            || node.hasType(te::IDs::TAKE) || node.hasType("AFM_DRUM_PAD") || node.hasType("SOUND");
        for (const auto* property : {"source", "AFM_PITCH_SOURCE", "AFM_PITCH_CACHE", "AFM_SAMPLER_SOURCE",
                                     "AFM_SAMPLE_SOURCE", "AFM_SAMPLE_CACHE", "AFM_SAMPLE_META", "AFM_SAMPLE_PASTE_SOURCE"}) {
            if (std::string_view(property) == "source" && !audioSource) continue;
            const auto name = node[property].toString();
            if (name.isEmpty()) continue;
            const auto file = edit ? te::SourceFileReference::findFileFromString(*edit, name) : folder.getChildFile(name);
            references.push_back({node, Identifier(property), file});
        }
        for (const auto& child : node) scan(scan, child);
    };
    visit(visit, state);
    return references;
}

inline Identifier mediaSizeField(const MediaReference& reference) {
    return Identifier("AFM_MEDIA_SIZE_" + reference.property.toString());
}

inline void recordMediaSizes(ValueTree state, const File& folder, te::Edit* edit = nullptr) {
    for (auto& reference : mediaReferences(state, folder, edit))
        if (reference.file.existsAsFile())
            reference.state.setProperty(mediaSizeField(reference), reference.file.getSize(), nullptr);
}

inline void setReference(MediaReference& reference, const File& path, const File& folder, UndoManager* undo = nullptr) {
    reference.state.setProperty(reference.property, path.isAChildOf(folder)
        ? path.getRelativePathFrom(folder).replaceCharacter('\\', '/') : path.getFullPathName(), undo);
    if (path.existsAsFile()) reference.state.setProperty(mediaSizeField(reference), path.getSize(), undo);
    if (reference.property == Identifier("AFM_PITCH_SOURCE")) {
        reference.state.setProperty("AFM_PITCH_SOURCE_SIZE", path.getSize(), undo);
        reference.state.setProperty("AFM_PITCH_SOURCE_MODIFIED", path.getLastModificationTime().toMilliseconds(), undo);
    }
}

inline void checkedCopy(const File& source, const File& destination) {
    require(source.existsAsFile() && !source.isSymbolicLink(), "Missing media: " + source.getFullPathName());
    require(destination.getParentDirectory().createDirectory().wasOk(), "Cannot create asset folder");
    const auto free = destination.getBytesFreeOnVolume();
    require(free < 0 || source.getSize() <= free, "Not enough disk space for project media");
    TemporaryFile temporary(destination);
    require(source.copyFileTo(temporary.getFile()) && temporary.getFile().getSize() == source.getSize()
        && temporary.overwriteTargetFileWithTemporary(), "Could not copy " + source.getFullPathName());
    destination.setLastModificationTime(source.getLastModificationTime());
}

inline void writeProject(const File& folder, const String& id, const ValueTree& state) {
    const auto edit = folder.getChildFile("session.tracktionedit");
    recordMediaSizes(state, folder);
    const auto xml = state.createXml();
    require(xml && xml->writeTo(edit), "Cannot write staged session");
    const auto manifest = folder.getChildFile("project.aimusic");
    writeJson(manifest, manifestData(id));
    readManifest(manifest);
    readEdit(edit);
    metadata(manifest);
}

inline void copyMedia(const File& from, const File& stage, ValueTree state, bool collectExternal, bool includeMedia,
    te::Edit* edit = nullptr, bool allowMissing = false) {
    std::map<File, File> files;
    for (auto& reference : mediaReferences(state, from, edit)) {
        const auto& source = reference.file;
        if (!includeMedia || (!source.isAChildOf(from) && !collectExternal)) {
            require(!includeMedia || allowMissing || source.existsAsFile(), "Missing media: " + source.getFullPathName());
            if (source != File()) setReference(reference, source, stage);
            continue;
        }
        if (!source.existsAsFile() && allowMissing) {
            if (source != File()) setReference(reference, source, stage);
            continue;
        }
        auto known = files.find(source);
        if (known == files.end()) {
            auto file = source.isAChildOf(from) ? stage.getChildFile(source.getRelativePathFrom(from))
                : stage.getChildFile("Assets").getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension(), false);
            require(file.isAChildOf(stage), "Invalid project asset path");
            if (!file.existsAsFile()) checkedCopy(source, file);
            known = files.emplace(source, file).first;
        }
        setReference(reference, known->second, stage);
    }
}

inline void copyProjectFiles(const File& from, const File& stage) {
    for (const auto& entry : RangedDirectoryIterator(from, false, "*", File::findFilesAndDirectories, File::FollowSymlinks::no)) {
        const auto file = entry.getFile();
        const auto name = file.getFileName();
        if (file.isSymbolicLink() || name == ".autosave" || name == ".versions" || name == ".session-path" || name == "session.tracktionedit"
            || name == "project-meta.json" || name.startsWith(".afm-stage-") || file.hasFileExtension("aimusic")
            || (name.startsWith("render-") && file.hasFileExtension("tracktionedit"))) continue;
        const auto target = stage.getChildFile(name);
        if (file.isDirectory()) {
            require(target.createDirectory().wasOk(), "Cannot stage project directory");
            copyProjectFiles(file, target);
        } else checkedCopy(file, target);
    }
}

} // namespace afm::projectHub
