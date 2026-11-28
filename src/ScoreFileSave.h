#pragma once
#include "TextSave.h"
#if JUCE_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace afm::scoreFiles {
using namespace juce;
inline constexpr size_t maxFileBytes = 32 * 1024 * 1024;

struct Export { String name, extension; MemoryBlock bytes; };

inline Export decode(const var& p, bool binaryOnly) {
    auto name = p["suggestedName"].toString().trim();
    require(p["suggestedName"].isString() && name.length() <= 180, "Invalid score export name");
    name = File::createLegalFileName(name).trimCharactersAtEnd(" .");
    if (name.isEmpty() || name == ".") name = "Score";
    const auto extension = p["extension"].toString().toLowerCase();
    MemoryBlock bytes;
    if (!binaryOnly && extension == "musicxml") {
        const auto text = p["text"].toString();
        require(p["text"].isString() && text.isNotEmpty() && text.getNumBytesAsUTF8() <= 16 * 1024 * 1024, "Invalid MusicXML export");
        bytes.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
    } else {
        const auto encoded = p["base64"].toString();
        require(extension == "pdf" && p["base64"].isString() && encoded.isNotEmpty()
            && encoded.length() % 4 == 0 && size_t(encoded.length()) <= (maxFileBytes + 2) / 3 * 4
            && encoded.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/="), "Invalid PDF export data");
        const auto pad = encoded.endsWith("==") ? 2 : encoded.endsWith("=") ? 1 : 0;
        require(!encoded.dropLastCharacters(pad).containsChar('='), "Invalid base64 padding");
        MemoryOutputStream stream;
        require(Base64::convertFromBase64(stream, encoded) && stream.getDataSize() <= maxFileBytes
            && stream.getDataSize() > 5 && std::memcmp(stream.getData(), "%PDF-", 5) == 0, "Invalid PDF export");
        bytes = stream.getMemoryBlock();
    }
    return { name, extension, std::move(bytes) };
}

inline std::vector<Export> decodeBatch(const var& p) {
    const auto* files = p["files"].getArray();
    require(files && !files->isEmpty() && files->size() <= 128, "Supply between 1 and 128 score files");
    std::vector<Export> entries;
    size_t total = 0;
    for (const auto& file : *files) {
        entries.push_back(decode(file, false));
        total += entries.back().bytes.getSize();
        require(total <= 64 * 1024 * 1024, "Score batch exceeds 64 MiB");
    }
    return entries;
}

inline String filename(const Export& entry) {
    return entry.name.endsWithIgnoreCase("." + entry.extension) ? entry.name : entry.name + "." + entry.extension;
}

inline File destination(Session& session, File file, bool userChosen) {
    // Check the chosen path before and after canonicalization so a junction
    // cannot redirect a headless test write to a different directory.
    file = canonicalTextPath(file);
    const auto project = canonicalTextPath(session.projectFolder);
    if (!userChosen) require(file.isAChildOf(project) || file == project, "Test export must stay in the project");
    for (const auto location : { File::windowsSystemDirectory, File::globalApplicationsDirectory,
                                 File::globalApplicationsDirectoryX86, File::commonApplicationDataDirectory }) {
        const auto system = File::getSpecialLocation(location);
        if (system != File()) {
            const auto path = canonicalTextPath(system);
            require(file != path && !file.isAChildOf(path), "Choose a folder outside Windows and Program Files");
        }
    }
    const auto windows = File::getSpecialLocation(File::windowsSystemDirectory).getParentDirectory();
    if (windows != File()) {
        const auto path = canonicalTextPath(windows);
        require(file != path && !file.isAChildOf(path), "Choose a folder outside Windows");
    }
    return file;
}

inline var save(Session& session, const Export& entry, const File& path, bool userChosen) {
    const auto target = destination(session, path.withFileExtension(entry.extension), userChosen);
    require(target.getParentDirectory().isDirectory(), "Export directory does not exist");
    TemporaryFile staged(target);
    require(staged.getFile().replaceWithData(entry.bytes.getData(), entry.bytes.getSize()), "Cannot write PDF export");
    require(staged.overwriteTargetFileWithTemporary(), "Cannot publish PDF export");
    return object({{"path", target.getFullPathName()}});
}

inline File publish(const File& staged, const File& proposed) {
    for (int suffix = 1; suffix <= 10000; ++suffix) {
        const auto target = suffix == 1 ? proposed : proposed.getSiblingFile(proposed.getFileNameWithoutExtension()
            + " (" + String(suffix) + ")" + proposed.getFileExtension());
        if (target.exists()) continue;
       #if JUCE_WINDOWS
        if (MoveFileW(staged.getFullPathName().toWideCharPointer(), target.getFullPathName().toWideCharPointer()))
            return target;
        const auto error = GetLastError();
        if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS || target.exists()) continue;
       #else
        std::error_code error;
        std::filesystem::create_hard_link(staged.getFullPathName().toRawUTF8(), target.getFullPathName().toRawUTF8(), error);
        if (!error) return target;
        if (error == std::errc::file_exists) continue;
       #endif
        throw std::runtime_error("Cannot publish score export");
    }
    throw std::runtime_error("No available filename for score export");
}

inline var saveBatch(Session& session, const std::vector<Export>& files, const File& path, bool userChosen) {
    const auto folder = destination(session, path, userChosen);
    require(folder.isDirectory(), "Export directory does not exist");
    std::vector<std::unique_ptr<TemporaryFile>> staging;
    std::vector<File> targets;
    for (const auto& entry : files) {
        const auto target = folder.getChildFile(filename(entry));
        const auto& temporary = staging.emplace_back(std::make_unique<TemporaryFile>(target));
        require(temporary->getFile().replaceWithData(entry.bytes.getData(), entry.bytes.getSize()), "Cannot stage score export");
        targets.push_back(target);
    }
    Array<var> paths;
    try {
        for (size_t i = 0; i < targets.size(); i++)
            paths.add(publish(staging[i]->getFile(), targets[i]).getFullPathName());
    } catch (const std::exception& error) {
        // Preserve completed files if the filesystem changes during publication.
        return object({{"paths", paths}, {"error", error.what()}});
    }
    return object({{"paths", paths}});
}
}
