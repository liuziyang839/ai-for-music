#include "../src/SCNetInference.h"
#include <chrono>
#define NOMINMAX
#include <windows.h>
#include <psapi.h>

int main(int argc, char** argv) {
    using namespace juce;
    using afm::analysis::need;
    using afm::analysis::record;
    if (argc != 2) return 2;
    const File configFile = File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[1]));
    const auto config = JSON::parse(configFile);
    var result;
    try {
        const auto began = std::chrono::steady_clock::now();
        afm::stems::SCNet model(File(config["applicationFolder"].toString()), config["modelId"].toString());
        const auto loaded = std::chrono::steady_clock::now();
        Array<var> rows;
        for (const auto& row : *config["inputs"].getArray()) {
            FileInputStream input(File(row["input"].toString()));
            need(input.openedOk() && input.getTotalLength() == afm::stems::segmentSamples*2*sizeof(float), "Invalid planar input");
            afm::stems::Stereo audio;
            for (auto& channel : audio) {
                channel.resize(afm::stems::segmentSamples);
                need(input.read(channel.data(), channel.size()*sizeof(float)) == (int)(channel.size()*sizeof(float)), "Input truncated");
            }
            const auto before = std::chrono::steady_clock::now();
            const double oldInference = model.inferenceSeconds;
            const auto stems = model.segment(audio, [](double, const String&){});
            FileOutputStream output(File(row["output"].toString()));
            need(output.openedOk() && output.setPosition(0) && output.truncate().wasOk(), "Output unavailable");
            for (const auto& source : stems) for (const auto& channel : source)
                need(output.write(channel.data(), channel.size()*sizeof(float)), "Output write failed");
            output.flush();
            rows.add(record({{"input", row["input"]}, {"output", row["output"]},
                {"inferenceSeconds", model.inferenceSeconds-oldInference},
                {"elapsedSeconds", std::chrono::duration<double>(std::chrono::steady_clock::now()-before).count()}}));
        }
        PROCESS_MEMORY_COUNTERS memory{}; memory.cb = sizeof(memory);
        need(GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)), "Cannot query peak memory");
        result = record({{"ok", true}, {"segments", rows}, {"threads", 2}, {"provider", "CPUExecutionProvider"},
            {"sessionSeconds", std::chrono::duration<double>(loaded-began).count()},
            {"elapsedSeconds", std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count()},
            {"inferenceSeconds", model.inferenceSeconds}, {"peakWorkingSetBytes", (int64)memory.PeakWorkingSetSize}});
    } catch (const std::exception& e) { result = record({{"ok", false}, {"error", String::fromUTF8(e.what())}}); }
    const File report(config["report"].toString());
    if (!report.replaceWithText(JSON::toString(result, true))) return 3;
    return (bool)result["ok"] ? 0 : 1;
}
