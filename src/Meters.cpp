#include "Meters.h"
#include "CueMix.h"
#include "BuiltinDynamics.h"
#include "BuiltinAnalysis.h"
#include "BuiltinSynth.h"
#include "BuiltinMultisample.h"
#include "BuiltinDrumSynth.h"
#include "BuiltinEPiano.h"
#include "BuiltinOrgan.h"
#include "BuiltinPhysMod.h"
#include "BuiltinGranular.h"
#include "DrumRack.h"
#include "BuiltinContinuity.h"
#include <cmath>

namespace afm {
using namespace juce;
namespace {
// The display's logarithmic frequency axis has a bounded pixel budget. Retain
// maxima in each display interval so narrow spectral peaks survive aggregation.
// plugin.telemetry continues to expose every uniformly spaced FFT bin.
var displayAnalysis(var data) {
    auto spectrum = data["spectrum"];
    if (!spectrum.isObject()) return data;
    constexpr int points = 256;
    const auto width = (double)spectrum["binWidthHz"];
    const auto nyquist = (double)data["sampleRate"] * .5;
    Array<var> frequencies;
    for (int point = 0; point < points; ++point)
        frequencies.add(20.0 * std::pow(nyquist / 20.0, (double)point / (points - 1)));
    for (auto& channel : *spectrum["channels"].getArray()) {
        for (const auto* field : {"averageDb", "peakHoldDb"}) {
            const auto* bins = channel[field].getArray();
            if (!bins || bins->isEmpty()) continue;
            Array<var> levels;
            for (int point = 0; point < points; ++point) {
                const auto centre = (double)frequencies[point];
                const auto low = point == 0 ? 0.0 : std::sqrt((double)frequencies[point - 1] * centre);
                const auto high = point == points - 1 ? nyquist : std::sqrt(centre * (double)frequencies[point + 1]);
                const auto first = jlimit(0, bins->size() - 1, (int)std::ceil(low / width));
                const auto last = jlimit(first, bins->size() - 1, std::max(first, (int)std::ceil(high / width) - 1));
                double maximum = -300;
                for (int bin = first; bin <= last; ++bin) maximum = std::max(maximum, (double)(*bins)[bin]);
                levels.add(std::round(maximum * 10) / 10.0);
            }
            channel.getDynamicObject()->setProperty(field, levels);
        }
    }
    spectrum.getDynamicObject()->setProperty("frequenciesHz", frequencies);
    return data;
}
}
Meters::Subscription::Subscription(te::LevelMeasurer& m) : measurer(&m) { m.addClient(client); }
Meters::Subscription::~Subscription() { if (measurer) measurer->removeClient(client); }
var Meters::Subscription::read(bool playing) {
    if (!playing) { client.reset(); return Array<var>{0.0, 0.0}; }
    auto gain = [](float db) { return std::isfinite(db) && db > -100.0f ? Decibels::decibelsToGain(db) : 0.0f; };
    const float left = gain(client.getAndClearAudioLevel(0).dB);
    const float right = client.getNumChannelsUsed() > 1 ? gain(client.getAndClearAudioLevel(1).dB) : left;
    return Array<var>{left, right};
}
var Meters::sample(Session& session, bool playing) {
    const juce::MessageManager::ScopedTaskObservation task("meters.sample");
    auto& edit = session.monitoredEdit();
    std::map<String, te::LevelMeasurer*> current;
    for (auto* track : te::getAudioTracks(edit))
        if (auto* plugin = track->getLevelMeterPlugin()) current.emplace(track->itemID.toString(), &plugin->measurer);
    for (auto it = tracks.begin(); it != tracks.end();) {
        auto found = current.find(it->first);
        if (found == current.end() || it->second->measurer.get() != found->second) it = tracks.erase(it);
        else ++it;
    }
    for (const auto& [id, measurer] : current)
        if (tracks.find(id) == tracks.end()) tracks.emplace(id, std::make_unique<Subscription>(*measurer));
    auto* context = edit.getCurrentPlaybackContext();
    auto* measurer = context ? &context->masterLevels : nullptr;
    if (master && master->measurer.get() != measurer) master.reset();
    if (!master && measurer) master = std::make_unique<Subscription>(*measurer);
    auto levels = object({});
    for (auto& [id, subscription] : tracks) levels.getDynamicObject()->setProperty(id, subscription->read(playing));
    auto devices = object({});
    for (auto* plugin : te::getAllPlugins(edit, true))
        if (isBuiltinDynamics(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinDynamicsStatistics(*plugin));
        else if (isBuiltinAnalysis(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), displayAnalysis(builtinAnalysisStatistics(*plugin)));
        else if (isBuiltinSynth(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinSynthStatistics(*plugin, object({{"light", true}})));
        else if (isBuiltinMultisample(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinMultisampleStatistics(*plugin, object({{"light", true}})));
        else if (isBuiltinDrumSynth(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinDrumSynthStatistics(*plugin, object({{"light", true}})));
        else if (isBuiltinEPiano(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinEPianoStatistics(*plugin, object({{"light", true}})));
        else if (isBuiltinOrgan(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinOrganStatistics(*plugin, object({{"light", true}})));
        else if (isBuiltinPhysMod(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinPhysModStatistics(*plugin, object({{"light", true}})));
        else if (isBuiltinGranular(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), builtinGranularStatistics(*plugin, object({{"light", true}})));
        else if (isModernSampler(*plugin)) devices.getDynamicObject()->setProperty(plugin->itemID.toString(), samplerStatistics(*plugin, object({{"light", true}})));
    return object({{"master", master ? master->read(playing) : var(Array<var>{0.0, 0.0})}, {"tracks", levels},
        {"cues", cueMetersSnapshot(edit, playing)}, {"plugins", devices}, {"recording", session.recordingMeters()},
        {"masterLoudness", session.builtinContinuity ? session.builtinContinuity->masterStatistics() : var()}});
}
}
