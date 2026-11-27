#pragma once
#include "SampleEditorDSP.h"

namespace afm::sampleEditor {
inline constexpr double maxPluginTailSeconds = 60;

var offlinePluginTargets(te::Engine&);
String offlineDeviceKind(te::Plugin&);
var captureOfflineDevice(te::Plugin&, const var&);
var offlinePluginParams(const var&);
void resolveOfflinePlugin(Step&, te::Engine&);
AudioBuffer<float> processOfflinePlugin(const AudioBuffer<float>&, double rate, Range, Step&, const File& scratch,
    const Progress&);
var runOfflinePluginWorker(const File& configFile);
}
