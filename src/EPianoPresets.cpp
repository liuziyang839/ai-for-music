// Factory sounds for afm_epiano: overrides of the tine defaults (EPianoDSP.cpp), checked for range and unknown ids by
// factorySoundProblems().
#include "EPianoDSP.h"
#include <cmath>
#include <utility>

namespace afm::epiano {
namespace {
struct Entry { const char* name; const char* category; std::vector<std::pair<const char*, double>> values; };
const std::vector<Entry>& entries() {
    static const std::vector<Entry> list{
        {"舞台经典", "音叉", {}},
        {"柔和抒情", "音叉", {{"bark", 10}, {"bell", -28}, {"treble", -3}, {"decay", 11}, {"velocity", 1.2}}},
        {"Suitcase 立体声", "音叉", {{"tremDepth", 70}, {"tremRate", 4.2}, {"bass", 3}, {"treble", 2}, {"bark", 25}, {"gain", -18}}},
        {"放克咆哮", "音叉", {{"bark", 75}, {"voicing", 34}, {"bell", -16}, {"drive", 6}, {"treble", 3}, {"gain", -8}}},
        {"水晶钟声", "音叉", {{"bell", -6}, {"bellDecay", 1200}, {"voicing", 62}, {"bark", 18}, {"decay", 12}, {"gain", -18}}},
        {"空心八度", "音叉", {{"voicing", 4}, {"bark", 40}, {"bell", -24}, {"gain", -16}}},
        {"过载舞台", "音叉", {{"bark", 55}, {"drive", 14}, {"bass", 2}, {"gain", -10}, {"tremDepth", 30}, {"tremMode", 1}, {"tremRate", 5}}},
        {"簧片经典", "簧片", {{"model", 1}, {"voicing", 35}, {"bark", 40}, {"bell", -30}, {"bellDecay", 150}, {"decay", 4.5}, {"release", 120}, {"gain", -18}}},
        {"簧片颤音", "簧片", {{"model", 1}, {"voicing", 35}, {"bark", 40}, {"bell", -30}, {"bellDecay", 150}, {"decay", 4.5}, {"release", 120},
            {"tremMode", 1}, {"tremDepth", 55}, {"tremRate", 5.6}, {"gain", -17}}},
        {"簧片咆哮", "簧片", {{"model", 1}, {"voicing", 55}, {"bark", 85}, {"bell", -26}, {"decay", 4}, {"release", 120}, {"drive", 8}, {"gain", -9}}},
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
