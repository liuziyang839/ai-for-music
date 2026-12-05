// Factory sounds for afm_multisample: playing styles applied on top of whatever
// SFZ/SF2 instrument is loaded (the instrument file itself is a state property,
// so these presets never replace it).
#include "MultisampleDSP.h"

namespace afm::multisample {
namespace {
struct Entry { const char* name; const char* category; std::vector<std::pair<const char*, float>> values; };
const std::vector<Entry>& entries() {
    static const std::vector<Entry> list{
        {"原样", "基础", {}},
        {"柔和", "音色", {{"filter", 2}, {"cutoff", 2800}, {"filterVelocity", 18}, {"velocity", .8f}}},
        {"明亮", "音色", {{"filter", 4}, {"cutoff", 120}, {"brightness", 0}, {"gain", -2}}},
        {"暗淡低保真", "音色", {{"filter", 3}, {"cutoff", 1800}, {"resonance", 3}, {"interpolation", 0}, {"width", .6f}}},
        {"长释放铺底", "包络", {{"attackScale", 6}, {"releaseScale", 5}, {"gain", -4}}},
        {"慢起音弦乐", "包络", {{"ampMode", 1}, {"attack", 450}, {"decay", 1000}, {"sustain", 100}, {"release", 1400}}},
        {"短促拨奏", "包络", {{"ampMode", 1}, {"attack", 1}, {"decay", 380}, {"sustain", 0}, {"release", 90}}},
        {"断奏", "包络", {{"ampMode", 1}, {"attack", 2}, {"decay", 160}, {"sustain", 35}, {"release", 60}}},
        {"干声（无释放采样）", "演奏", {{"releaseTriggers", 0}}},
        {"无踏板", "演奏", {{"pedal", 0}}},
        {"动态压缩", "演奏", {{"velocity", .45f}, {"gain", -1}}},
        {"夸张力度", "演奏", {{"velocity", 1.6f}, {"filterVelocity", 12}, {"filter", 2}, {"cutoff", 4000}}},
        {"随机轮换", "演奏", {{"roundRobin", 1}}},
        {"快速触键", "演奏", {{"startOffset", 12}}},
        {"宽立体声", "空间", {{"width", 1.6f}}},
        {"单声道", "空间", {{"width", 0}}},
    };
    return list;
}
}

const std::vector<FactorySound>& factorySounds() {
    static const std::vector<FactorySound> sounds = [] {
        std::vector<FactorySound> result;
        for (const auto& entry : entries()) {
            FactorySound sound{entry.name, entry.category, defaultSettings()};
            for (const auto& [id, value] : entry.values) {
                const auto index = parameterIndex(id);
                if (index >= 0) sound.values[(size_t)index] = value;
            }
            result.push_back(sound);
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
