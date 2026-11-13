#include "../src/SCNetInference.h"
#include <chrono>
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <atomic>
#include <thread>

// Opt-in diagnostic sampling stays outside the production worker. DXGI reports
// this process's GPU allocations, separately from its Windows working set.
class MemoryProbe {
public:
    MemoryProbe() {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            SIZE_T largest = 0;
            for (UINT index = 0;; ++index) {
                Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
                if (factory->EnumAdapters1(index, &candidate) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_ADAPTER_DESC1 description{};
                if (SUCCEEDED(candidate->GetDesc1(&description))
                    && !(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                    && description.DedicatedVideoMemory > largest) {
                    largest = description.DedicatedVideoMemory;
                    candidate.As(&adapter);
                }
            }
        }
        worker = std::thread([this] {
            while (!done.load()) {
                sample();
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            sample();
        });
    }
    ~MemoryProbe() { stop(); }
    void setPhase(int value) { phase.store(value); }
    juce::var resources() const {
        DWORD handles = 0;
        afm::analysis::need(GetProcessHandleCount(GetCurrentProcess(), &handles), "Cannot query handles");
        DXGI_QUERY_VIDEO_MEMORY_INFO local{}, nonlocal{};
        if (adapter) afm::analysis::need(
            SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local))
            && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonlocal)),
            "Cannot query GPU allocations");
        return afm::analysis::record({{"handles", (int)handles}, {"gpuCountersAvailable", adapter != nullptr},
            {"gpuLocalBytes", (juce::int64)local.CurrentUsage},
            {"gpuNonlocalBytes", (juce::int64)nonlocal.CurrentUsage}});
    }
    juce::var finish() {
        stop();
        return afm::analysis::record({{"intervalMilliseconds", 10}, {"samples", samples},
            {"gpuCountersAvailable", adapter != nullptr}});
    }
private:
    static juce::var composition(SIZE_T workingSetSize) {
        const SIZE_T pageSize = 4096;
        std::vector<ULONG_PTR> buffer(2 + 2 * workingSetSize / pageSize);
        if (!QueryWorkingSet(GetCurrentProcess(), buffer.data(), (DWORD)(buffer.size() * sizeof(ULONG_PTR)))) return {};
        auto* set = reinterpret_cast<PSAPI_WORKING_SET_INFORMATION*>(buffer.data());
        std::sort(set->WorkingSetInfo, set->WorkingSetInfo + set->NumberOfEntries,
            [](const auto& left, const auto& right) { return left.VirtualPage < right.VirtualPage; });
        MEMORY_BASIC_INFORMATION region{};
        ULONG_PTR end = 0;
        juce::int64 privateBytes = 0, mappedBytes = 0, imageBytes = 0, otherBytes = 0;
        for (ULONG_PTR index = 0; index < set->NumberOfEntries; ++index) {
            const ULONG_PTR address = set->WorkingSetInfo[index].VirtualPage * pageSize;
            if (address >= end) {
                if (!VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region))) return {};
                end = reinterpret_cast<ULONG_PTR>(region.BaseAddress) + region.RegionSize;
            }
            switch (region.Type) {
                case MEM_PRIVATE: privateBytes += pageSize; break;
                case MEM_MAPPED: mappedBytes += pageSize; break;
                case MEM_IMAGE: imageBytes += pageSize; break;
                default: otherBytes += pageSize; break;
            }
        }
        return afm::analysis::record({{"residentPrivateBytes", privateBytes}, {"residentMappedBytes", mappedBytes},
            {"residentImageBytes", imageBytes}, {"residentOtherBytes", otherBytes}});
    }
    void stop() {
        done.store(true);
        if (worker.joinable()) worker.join();
    }
    void sample() {
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) return;
        DXGI_QUERY_VIDEO_MEMORY_INFO local{}, nonlocal{};
        if (adapter) {
            adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
            adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonlocal);
        }
        const char* phases[]{"loading", "loaded", "input", "stft", "inference_and_inverse", "writing", "released"};
        auto row = afm::analysis::record({
            {"seconds", std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count()},
            {"phase", phases[phase.load()]}, {"workingSetBytes", (juce::int64)memory.WorkingSetSize},
            {"peakWorkingSetBytes", (juce::int64)memory.PeakWorkingSetSize},
            {"commitBytes", (juce::int64)memory.PrivateUsage}, {"peakCommitBytes", (juce::int64)memory.PeakPagefileUsage},
            {"gpuLocalBytes", (juce::int64)local.CurrentUsage}, {"gpuNonlocalBytes", (juce::int64)nonlocal.CurrentUsage},
            {"gpuLocalBudgetBytes", (juce::int64)local.Budget}, {"gpuNonlocalBudgetBytes", (juce::int64)nonlocal.Budget}});
        if (memory.WorkingSetSize > lastClassifiedSize + 128 * 1024 * 1024 || phase.load() != lastPhase) {
            row.getDynamicObject()->setProperty("composition", composition(memory.WorkingSetSize));
            lastClassifiedSize = memory.WorkingSetSize;
            lastPhase = phase.load();
        }
        samples.add(row);
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter;
    std::atomic<bool> done{false};
    std::atomic<int> phase{0};
    SIZE_T lastClassifiedSize = 0;
    int lastPhase = -1;
    std::thread worker;
    juce::Array<juce::var> samples;
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
};

int main(int argc, char** argv) {
    using namespace juce;
    using afm::analysis::need;
    using afm::analysis::record;
    if (argc != 2) return 2;
    const File configFile = File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[1]));
    const auto config = JSON::parse(configFile);
    var result;
    std::unique_ptr<MemoryProbe> probe;
    if ((bool)config["measureMemory"]) probe = std::make_unique<MemoryProbe>();
    try {
        Array<var> resourceCycles;
        const int cycles = config.hasProperty("resourceCycles") ? jlimit(1, 50, (int)config["resourceCycles"]) : 1;
        for (int cycle = 0; cycle < cycles; ++cycle) {
        if (probe) probe->setPhase(0);
        const auto before = probe ? probe->resources() : var{};
        {
        const auto began = std::chrono::steady_clock::now();
        afm::stems::SCNet model(File(config["applicationFolder"].toString()), config["modelId"].toString(),
            config.hasProperty("threads") ? (int)config["threads"] : 2,
            config.hasProperty("provider") ? config["provider"].toString() : String("auto"));
        const auto loaded = std::chrono::steady_clock::now();
        if (probe) {
            probe->setPhase(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        Array<var> rows;
        bool injectedGpuFailure = false;
        for (const auto& row : *config["inputs"].getArray()) {
            if (probe) probe->setPhase(2);
            FileInputStream input(File(row["input"].toString()));
            need(input.openedOk() && input.getTotalLength() == afm::stems::segmentSamples*2*sizeof(float), "Invalid planar input");
            afm::stems::Stereo audio;
            for (auto& channel : audio) {
                channel.resize(afm::stems::segmentSamples);
                need(input.read(channel.data(), channel.size()*sizeof(float)) == (int)(channel.size()*sizeof(float)), "Input truncated");
            }
            const auto before = std::chrono::steady_clock::now();
            const double oldInference = model.inferenceSeconds;
            if (probe) probe->setPhase(3);
            const auto stems = model.segment(audio, [&](double progress, const String& message){
                if (probe) probe->setPhase(progress < 1 ? 4 : 5);
                if ((bool)config["injectGpuFailure"] && !injectedGpuFailure && message.contains("GPU")) {
                    injectedGpuFailure = true;
                    throw std::runtime_error("Injected GPU segment failure");
                }
            });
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
        result = record({{"ok", true}, {"segments", rows}, {"execution", model.executionInfo()},
            {"injectedGpuFailure", injectedGpuFailure},
            {"sessionSeconds", std::chrono::duration<double>(loaded-began).count()},
            {"elapsedSeconds", std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count()},
            {"inferenceSeconds", model.inferenceSeconds}, {"stftSeconds", model.stftSeconds}, {"istftSeconds", model.istftSeconds},
            {"peakWorkingSetBytes", (int64)memory.PeakWorkingSetSize}});
        if (probe) result.getDynamicObject()->setProperty("resourcesBeforeDestruction", probe->resources());
        }
        if (probe) {
            probe->setPhase(6);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            resourceCycles.add(record({{"cycle", cycle + 1}, {"before", before}, {"released", probe->resources()},
                {"execution", result["execution"]}, {"beforeDestruction", result["resourcesBeforeDestruction"]}}));
            result.getDynamicObject()->setProperty("resourceCycles", resourceCycles);
            need(File(config["report"].toString()).replaceWithText(JSON::toString(result, true)),
                "Cannot write lifecycle checkpoint");
        }
        }
        if (probe) result.getDynamicObject()->setProperty("resourceCycles", resourceCycles);
    } catch (const std::exception& e) { result = record({{"ok", false}, {"error", String::fromUTF8(e.what())}}); }
    if (probe) {
        probe->setPhase(6);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        result.getDynamicObject()->setProperty("memoryProbe", probe->finish());
    }
    const File report(config["report"].toString());
    if (!report.replaceWithText(JSON::toString(result, true))) return 3;
    return (bool)result["ok"] ? 0 : 1;
}
