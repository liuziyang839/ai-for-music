#pragma once
#include "Session.h"
#include <filesystem>
namespace afm {
inline juce::String textSaveExtension(const juce::var& p) {
    require(p["extension"].isString(), "Extension must be a string");
    auto extension = p["extension"].toString().trimCharactersAtStart(".");
    require(extension.isNotEmpty() && extension.length() <= 16 && extension.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"), "Invalid text extension");
    require(p["text"].isString() && p["text"].toString().getNumBytesAsUTF8() <= 16 * 1024 * 1024, "Text must be a string of at most 16 MiB");
    return extension;
}
inline juce::File canonicalTextPath(const juce::File& file) {
    return juce::File(juce::String(std::filesystem::weakly_canonical(std::filesystem::path(file.getFullPathName().toWideCharPointer())).wstring().c_str()));
}
/** userChosen: the path came from the save dialog, so any folder the user picked is fine except system
    and program folders. Otherwise (test path) only the project or new files in personal folders. */
inline juce::var saveTextFile(Session& session, const juce::var& p, juce::File destination, bool userChosen = false) {
    const auto extension = textSaveExtension(p);
    destination = canonicalTextPath(destination.withFileExtension(extension));
    const auto project = canonicalTextPath(session.projectFolder);
    bool allowed = destination.isAChildOf(project);
    if (userChosen) {
        allowed = true;
        for (auto location : {juce::File::windowsSystemDirectory, juce::File::globalApplicationsDirectory, juce::File::globalApplicationsDirectoryX86,
                              juce::File::commonApplicationDataDirectory}) {
            const auto system = juce::File::getSpecialLocation(location);
            if (system != juce::File() && destination.isAChildOf(canonicalTextPath(system))) allowed = false;
        }
        const auto windows = juce::File::getSpecialLocation(juce::File::windowsSystemDirectory).getParentDirectory();
        if (windows != juce::File() && destination.isAChildOf(canonicalTextPath(windows))) allowed = false;
    }
    // Outside the project only new files in personal document folders are permitted.
    for (auto location : {juce::File::userDocumentsDirectory, juce::File::userDesktopDirectory, juce::File::userMusicDirectory})
        allowed = allowed || (!destination.exists() && destination.isAChildOf(canonicalTextPath(juce::File::getSpecialLocation(location))));
    require(allowed && destination.getParentDirectory().isDirectory(),
        userChosen ? "Choose a folder outside Windows and Program Files" : "Choose a project or personal document folder; external existing files cannot be overwritten");
    juce::TemporaryFile temporary(destination);
    require(temporary.getFile().replaceWithText(p["text"].toString(), false, false, nullptr), "Cannot write text export");
    require(temporary.overwriteTargetFileWithTemporary(), "Cannot publish text export");
    return object({{"path", destination.getFullPathName()}});
}
}
