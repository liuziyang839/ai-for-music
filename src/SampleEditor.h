#pragma once
#include "SampleEditorDSP.h"

namespace afm::sampleEditor {
var describeClip(te::WaveAudioClip&, const Session* = nullptr);
bool changesStack(const String& method);

struct Target {
    String id;
    Source source;
    ValueTree oldStack;
    Steps before, after;
    File current, output;
};

struct RenderJob {
    String method, clipId;
    ValueTree editState;
    File folder;
    std::vector<Target> targets;
    std::optional<Step> previewStep;
    bool allCopies = false;
    File previewFile;
    std::atomic<double> progress{0};
    std::atomic<bool> cancelled{false};
    std::future<void> worker;

    void render();
};
}
