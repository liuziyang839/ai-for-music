#pragma once
#include "ProjectCopies.h"

namespace afm::projectHub {
using namespace juce;

inline Array<File> versionFiles(const File& project) {
    auto files = project.getChildFile(".versions").findChildFiles(File::findFiles, false, "*.tracktionedit");
    for (int i = files.size(); --i >= 0;) {
        const auto name = files[i].getFileName();
        if (files[i].isSymbolicLink() || (!name.startsWith("manual-") && !name.startsWith("auto-"))) files.remove(i);
    }
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) {
        const auto left = a.getLastModificationTime(), right = b.getLastModificationTime();
        return left != right ? left > right : a.getFileName().compare(b.getFileName()) > 0;
    });
    return files;
}

inline void saveVersion(const File& project, const File& source, bool automatic, int autoLimit) {
    const auto history = project.getChildFile(".versions");
    require(history.createDirectory().wasOk(), "Cannot create project history");
    const auto id = String(automatic ? "auto-" : "manual-") + String(Time::currentTimeMillis()) + "-" + Uuid().toString();
    checkedCopy(source, history.getChildFile(id + ".tracktionedit"));
    auto files = versionFiles(project);
    int autoCount = 0;
    for (const auto& file : files) if (file.getFileName().startsWith("auto-") && ++autoCount > autoLimit)
        file.deleteFile();
    files = versionFiles(project);
    while (files.size() > 50) {
        int index = files.size() - 1;
        while (index >= 0 && !files[index].getFileName().startsWith("auto-")) --index;
        if (index < 0) index = files.size() - 1;
        if (!files[index].deleteFile()) break;
        files.remove(index);
    }
}

inline var versionInfo(const File& file, const String& kind) {
    return object({{"id", file.getFileNameWithoutExtension()}, {"kind", kind},
        {"createdAt", file.getLastModificationTime().toMilliseconds()}, {"bytes", file.getSize()}});
}

inline File selectVersion(const File& folder, const String& id) {
    if (id == "recovery" || id == "offered") {
        const auto file = folder.getChildFile(".autosave").getChildFile(id + ".tracktionedit");
        require(file.existsAsFile(), "Recovery snapshot not found");
        return file;
    }
    for (const auto& file : versionFiles(folder)) if (file.getFileNameWithoutExtension() == id) return file;
    throw std::runtime_error("Project version not found");
}

} // namespace afm::projectHub
