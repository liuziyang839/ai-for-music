// Factory sounds for afm_physmod: overrides of the defaults (PhysModDSP.cpp), checked for range and unknown ids by
// factorySoundProblems().
#include "PhysModDSP.h"
#include <cmath>
#include <utility>

namespace afm::physmod {
namespace {
struct Entry { const char* name; const char* category; std::vector<std::pair<const char*, double>> values; };
const std::vector<Entry>& entries() {
    static const std::vector<Entry> list{
        {"尼龙吉他", "拨弦", {{"decay", 3}, {"damping", 55}, {"hardness", 35}, {"position", 15}, {"body", 60}}},
        {"钢弦吉他", "拨弦", {{"decay", 5}, {"damping", 28}, {"hardness", 72}, {"position", 12}, {"body", 45}}},
        {"竖琴", "拨弦", {{"decay", 6}, {"damping", 35}, {"hardness", 40}, {"position", 30}, {"body", 25}, {"spread", 60}}},
        {"大键琴", "拨弦", {{"decay", 4}, {"damping", 18}, {"hardness", 95}, {"position", 8}, {"body", 30}, {"release", 120}}},
        {"拨弦贝斯", "拨弦", {{"decay", 6}, {"damping", 70}, {"hardness", 30}, {"position", 20}, {"body", 20}, {"spread", 0}, {"tone", -3}}},
        {"马林巴", "敲击", {{"model", 1}, {"gain", -10}, {"material", 0}, {"decay", 1.2}, {"damping", 60}, {"hardness", 45}, {"position", 30}, {"body", 30}}},
        {"颤音琴", "敲击", {{"model", 1}, {"gain", -10}, {"material", 0}, {"decay", 9}, {"damping", 30}, {"hardness", 55}, {"position", 35}, {"body", 10},
            {"release", 600}}},
        {"钢片琴", "敲击", {{"model", 1}, {"gain", -12}, {"material", 1}, {"decay", 5}, {"damping", 30}, {"hardness", 85}, {"position", 22}, {"body", 0}}},
        {"教堂钟", "敲击", {{"model", 1}, {"gain", -19}, {"material", 2}, {"decay", 14}, {"damping", 22}, {"hardness", 70}, {"position", 20}, {"body", 0},
            {"release", 3000}, {"spread", 10}}},
        {"手鼓", "敲击", {{"model", 1}, {"gain", -12}, {"material", 3}, {"decay", 1.4}, {"damping", 55}, {"hardness", 40}, {"position", 25}, {"body", 40}}},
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
