// Factory registrations for afm_organ: drawbar settings written the organist's way ("888000000" = 16' 5 1/3' 8' ...
// 1'), plus overrides of the defaults (OrganDSP.cpp). Checked for range and unknown ids by factorySoundProblems().
#include "OrganDSP.h"
#include <cmath>
#include <utility>

namespace afm::organ {
namespace {
struct Entry { const char* name; const char* category; const char* drawbars; std::vector<std::pair<const char*, double>> values; };
const std::vector<Entry>& entries() {
    static const std::vector<Entry> list{
        {"爵士 888 打击", "爵士", "888000000", {{"perc", 1}, {"percHarmonic", 1}, {"percDecay", 450}, {"percLevel", -3}}},
        {"爵士二次打击", "爵士", "888000000", {{"perc", 1}, {"percHarmonic", 0}, {"percDecay", 1600}, {"percLevel", 0}}},
        {"灵魂乐 886", "灵魂乐", "886000000", {{"vibrato", 6}, {"click", 40}}},
        {"福音全开", "福音", "888888888", {{"vibrato", 6}, {"leslie", 2}, {"gain", -22}}},
        {"摇滚咆哮", "摇滚", "888800000", {{"drive", 14}, {"leslie", 2}, {"click", 70}, {"gain", -12}}},
        {"过载全开", "摇滚", "888888888", {{"drive", 18}, {"leslie", 2}, {"click", 80}, {"gain", -14}}},
        {"柔和抒情", "抒情", "008600000", {{"vibrato", 5}, {"click", 15}, {"gain", -12}}},
        {"长笛", "抒情", "008000000", {{"vibrato", 2}, {"click", 20}, {"gain", -12}}},
        {"雷鬼跳音", "雷鬼", "008800000", {{"click", 85}, {"leslie", 0}}},
        {"空灵高低", "氛围", "800000008", {{"vibrato", 6}, {"leakage", -60}}},
    };
    return list;
}
}

const std::vector<FactorySound>& factorySounds() {
    static const std::vector<FactorySound> sounds = [] {
        std::vector<FactorySound> result;
        for (const auto& entry : entries()) {
            auto values = defaultSettings();
            for (int d = 0; d < drawbarCount && entry.drawbars[d]; ++d) values[(size_t)(db16 + d)] = (float)(entry.drawbars[d] - '0');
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
        for (const auto& entry : entries()) {
            const std::string bars = entry.drawbars;
            if (bars.size() != drawbarCount || bars.find_first_not_of("012345678") != std::string::npos)
                result.push_back(std::string(entry.name) + ": drawbars must be nine digits 0..8");
            for (const auto& [id, value] : entry.values) {
                const auto index = parameterIndex(id);
                if (index < 0) { result.push_back(std::string(entry.name) + ": unknown parameter " + id); continue; }
                const auto& spec = specs[(size_t)index];
                if (value < spec.minimum || value > spec.maximum) result.push_back(std::string(entry.name) + ": " + id + " out of range");
                if (spec.step >= 1 && value != std::round(value)) result.push_back(std::string(entry.name) + ": " + id + " must be whole");
            }
        }
        return result;
    }();
    return problems;
}
}
