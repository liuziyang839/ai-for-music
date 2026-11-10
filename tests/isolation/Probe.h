#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "Transport.h"
#include <functional>
#include <thread>

namespace isolation {
using namespace juce;
inline var object(std::initializer_list<std::pair<Identifier, var>> fields) {
    auto* o = new DynamicObject; for (const auto& f : fields) o->setProperty(f.first, f.second); return var(o);
}
inline void require(bool ok, const String& message) { if (!ok) throw std::runtime_error(message.toStdString()); }
inline var load(const File& f) { return JSON::parse(f); }
inline void save(const File& f, const var& v) { require(f.replaceWithText(JSON::toString(v)), "write JSON " + f.getFullPathName()); }
inline std::wstring wide(const String& s) { return s.toWideCharPointer(); }
inline std::wstring executable() { return wide(File::getSpecialLocation(File::currentExecutableFile).getFullPathName()); }
var describeStats(std::vector<double> values, double blockUs);
void serveAudio(Slot&, int spin, const std::function<void(Shared&)>&);
int pluginChild(const File& config);
var pluginTest(const var& config);
}
