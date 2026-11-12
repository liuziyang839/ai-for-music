#include "Meters.h"
#include "BuiltinDynamics.h"
#include <cmath>

namespace afm {
using namespace juce;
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
    return object({{"master", master ? master->read(playing) : var(Array<var>{0.0, 0.0})}, {"tracks", levels}, {"plugins", devices}});
}
}
