// Factory sounds for afm_granular: overrides of the defaults (GranularDSP.cpp), checked for range and unknown ids by
// factorySoundProblems().
#include "GranularDSP.h"
#include <cmath>
#include <utility>

namespace afm::granular {
namespace {
struct Entry { const char* name; const char* category; std::vector<std::pair<const char*, double>> values; };
const std::vector<Entry>& entries() {
    static const std::vector<Entry> list{
        {"弦乐云", "纹理", {{"source", 2}, {"position", 30}, {"spray", 20}, {"size", 180}, {"density", 30}, {"detune", 12}, {"spread", 70},
            {"attack", 800}, {"release", 2500}}},
        {"冻结人声", "纹理", {{"source", 3}, {"position", 50}, {"spray", 3}, {"size", 250}, {"density", 20}, {"detune", 6}, {"spread", 60}}},
        {"元音漂移", "纹理", {{"source", 3}, {"position", 5}, {"scan", 8}, {"spray", 5}, {"size", 120}, {"density", 25}, {"spread", 50}}},
        {"钟声尘埃", "闪烁", {{"source", 4}, {"position", 10}, {"spray", 60}, {"size", 40}, {"density", 60}, {"jitter", 80}, {"pitch", 12},
            {"detune", 30}, {"spread", 100}, {"attack", 50}, {"release", 3000}}},
        {"玻璃颗粒", "闪烁", {{"source", 0}, {"size", 20}, {"density", 80}, {"jitter", 100}, {"pitch", 12}, {"detune", 50}, {"spread", 100},
            {"attack", 20}, {"release", 1200}}},
        {"风声", "氛围", {{"source", 5}, {"scan", 10}, {"spray", 30}, {"size", 300}, {"density", 15}, {"spread", 80}, {"attack", 1200}, {"release", 3000}}},
        {"扫频上升", "氛围", {{"source", 1}, {"position", 0}, {"scan", 20}, {"spray", 2}, {"size", 150}, {"density", 30}, {"spread", 40}}},
        {"低频冥想", "氛围", {{"source", 2}, {"pitch", -12}, {"size", 400}, {"density", 12}, {"detune", 8}, {"attack", 1500}, {"release", 4000},
            {"tone", -4}}},
        {"卡顿", "节奏", {{"source", 2}, {"scan", 25}, {"spray", 0}, {"size", 30}, {"density", 12}, {"jitter", 0}, {"shape", 20}, {"attack", 5},
            {"release", 200}}},
        {"稀疏点描", "节奏", {{"source", 4}, {"spray", 100}, {"size", 15}, {"density", 6}, {"jitter", 100}, {"detune", 0}, {"spread", 100},
            {"attack", 5}, {"release", 800}}},
    };
    return list;
}
}

const std::vector<FactorySound>& factorySounds() {
    static const std::vector<FactorySound> sounds = [] {
        std::vector<FactorySound> result;
        for (const auto& entry : entries()) {
            auto values = defaultSettings();
            for (const auto& [id, value] : entry.values) {
                const auto index = parameterIndex(id);
                if (index >= 0) values[(size_t)index] = (float)value;
            }
            result.push_back({entry.name, entry.category, values});
        }
        return result;
    }();
    return sounds;
}

const std::vector<std::string>& factorySoundProblems() {
    static const std::vector<std::string> problems = [] {
        std::vector<std::string> result;
        const auto specs = parameterSpecs();
        for (const auto& entry : entries())
            for (const auto& [id, value] : entry.values) {
                const auto index = parameterIndex(id);
                if (index < 0) { result.push_back(std::string(entry.name) + ": unknown parameter " + id); continue; }
                const auto& spec = specs[(size_t)index];
                if (value < spec.minimum || value > spec.maximum) result.push_back(std::string(entry.name) + ": " + id + " out of range");
                if (spec.step >= 1 && value != std::round(value)) result.push_back(std::string(entry.name) + ": " + id + " must be whole");
            }
        return result;
    }();
    return problems;
}
}
