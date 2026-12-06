// Factory kits for afm_drumsynth: overrides of the 808-style defaults (DrumSynthDSP.cpp), checked for range and
// unknown ids by factorySoundProblems().
#include "DrumSynthDSP.h"
#include <cmath>
#include <utility>

namespace afm::drumsynth {
namespace {
struct Entry { const char* name; const char* category; std::vector<std::pair<const char*, double>> values; };
const std::vector<Entry>& entries() {
    static const std::vector<Entry> list{
        {"808 经典", "经典", {}},
        {"909 风格", "经典", {{"kickPitch", 56}, {"kickSweep", 30}, {"kickSweepTime", 20}, {"kickDecay", 360}, {"kickNoise", 18}, {"kickTone", 6000}, {"kickDrive", 6},
            {"snarePitch", 215}, {"snareNoise", 72}, {"snareTone", 4200}, {"snareDecay", 210}, {"clapTone", 7500}, {"clapDecay", 260},
            {"hatClosedTone", 8500}, {"hatClosedDecay", 45}, {"hatClosedNoise", 55}, {"hatOpenTone", 8500}, {"hatOpenDecay", 380}, {"hatOpenNoise", 55},
            {"tomLowSweep", 10}, {"tomMidSweep", 10}, {"tomHighSweep", 10}}},
        {"Trap 长底鼓", "嘻哈", {{"kickPitch", 44}, {"kickSweep", 19}, {"kickSweepTime", 45}, {"kickDecay", 1900}, {"kickDrive", 9}, {"kickNoise", 4},
            {"snarePitch", 205}, {"snareDecay", 170}, {"snareNoise", 65}, {"clapDecay", 220}, {"clapLevel", 2},
            {"hatClosedDecay", 32}, {"hatClosedTone", 9000}, {"hatOpenDecay", 300}, {"gain", -6}}},
        {"Boom Bap", "嘻哈", {{"kickPitch", 58}, {"kickSweep", 14}, {"kickSweepTime", 30}, {"kickDecay", 420}, {"kickNoise", 20}, {"kickTone", 2500},
            {"snarePitch", 180}, {"snareNoise", 70}, {"snareTone", 2200}, {"snareDecay", 280}, {"snareDrive", 6},
            {"hatClosedTone", 5500}, {"hatClosedDecay", 55}, {"hatOpenTone", 5500}}},
        {"Techno 硬底鼓", "电子", {{"kickPitch", 50}, {"kickSweep", 36}, {"kickSweepTime", 24}, {"kickDecay", 430}, {"kickDrive", 14}, {"kickNoise", 12},
            {"kickTone", 7000}, {"clapPitch", 1400}, {"clapDecay", 380}, {"hatClosedTone", 9500}, {"hatClosedDecay", 40}, {"hatOpenTone", 9500},
            {"hatOpenDecay", 260}, {"gain", -5}}},
        {"电子 Synth Pop", "电子", {{"tomLowPitch", 110}, {"tomMidPitch", 150}, {"tomHighPitch", 200}, {"tomLowSweep", 18}, {"tomMidSweep", 18},
            {"tomHighSweep", 18}, {"tomLowSweepTime", 120}, {"tomMidSweepTime", 110}, {"tomHighSweepTime", 100}, {"tomLowNoise", 0}, {"tomMidNoise", 0},
            {"tomHighNoise", 0}, {"snareNoise", 45}, {"snarePitch", 240}, {"snareSweep", 10}, {"kickDecay", 380}}},
        {"Lo-Fi 温暖", "风格", {{"kickTone", 1500}, {"kickNoise", 3}, {"kickDrive", 4}, {"snareTone", 1600}, {"snareNoise", 50}, {"snareDrive", 5},
            {"clapTone", 3000}, {"hatClosedTone", 4200}, {"hatOpenTone", 4200}, {"hatClosedNoise", 25}, {"hatOpenNoise", 25}, {"gain", -2}}},
        {"原声感", "风格", {{"kickPitch", 62}, {"kickSweep", 12}, {"kickSweepTime", 50}, {"kickDecay", 380}, {"kickNoise", 22}, {"kickTone", 2500},
            {"snarePitch", 175}, {"snareNoise", 78}, {"snareDecay", 320}, {"snareTone", 2600}, {"tomLowNoise", 18}, {"tomMidNoise", 18},
            {"tomHighNoise", 18}, {"tomLowSweep", 5}, {"tomMidSweep", 5}, {"tomHighSweep", 5}, {"hatClosedNoise", 60}, {"hatOpenNoise", 60}}},
        {"极简 Minimal", "风格", {{"kickDecay", 240}, {"kickSweep", 18}, {"kickNoise", 4}, {"snareDecay", 140}, {"clapDecay", 140},
            {"hatClosedDecay", 28}, {"hatOpenDecay", 180}, {"tomLowDecay", 220}, {"tomMidDecay", 200}, {"tomHighDecay", 180}}},
        {"工业失真", "风格", {{"kickDrive", 22}, {"snareDrive", 18}, {"clapDrive", 14}, {"hatClosedDrive", 10}, {"hatOpenDrive", 10},
            {"tomLowDrive", 16}, {"tomMidDrive", 16}, {"tomHighDrive", 16}, {"kickNoise", 15}, {"gain", -9}}},
        {"柔和 Ambient", "风格", {{"kickDecay", 900}, {"kickTone", 1200}, {"kickNoise", 2}, {"snareDecay", 600}, {"snareTone", 1800}, {"clapDecay", 900},
            {"clapTone", 3500}, {"hatClosedTone", 5000}, {"hatOpenDecay", 1400}, {"hatOpenTone", 5000}, {"tomLowDecay", 1100}, {"tomMidDecay", 1000},
            {"tomHighDecay", 900}, {"velocity", .6f}}},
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
