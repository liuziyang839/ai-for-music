#pragma once

#include "Session.h"
#include <atomic>

namespace afm {
struct LibraryItem {
    String path, filename, folder, pack, category, kind, key;
    juce::int64 modified = 0, size = 0;
    double bpm = 0, durationSeconds = 0, sampleRate = 0;
    int channels = 0;
    String folderCategory;
};

using LibraryIndex = std::map<String, LibraryItem>;

struct LibraryScan {
    std::atomic<bool> cancelled{false};
    std::atomic<double> progress{0};
    std::atomic<int> scanned{0};
    std::unique_ptr<juce::TemporaryFile> stagedIndex;
    std::future<std::pair<std::shared_ptr<const LibraryIndex>, var>> worker;
};

struct SampleLibrary {
    explicit SampleLibrary(juce::File directory);
    juce::File directory;
    std::shared_ptr<const LibraryIndex> index;
    var annotations;
    bool hasLegacyClassification = false;
    var item(const LibraryItem&) const;
    var kits(const var&) const;
};
}
