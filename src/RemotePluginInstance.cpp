#include "RemotePluginInstance.h"
#include "../tests/isolation/Transport.h"
#include <psapi.h>
#include <mutex>
namespace afm::isolationGate {
using namespace juce;
using namespace isolation;
std::atomic<int64_t> graphDeadline{0}, calls{0}, fallbacks{0}, exits{0}, missingInput{0};
namespace {
std::atomic<int64_t> maxWaitTicks{0}, waitTicks{0}, waits{0}, timeouts{0};
std::mutex registryMutex;
std::vector<HANDLE> processes;
class GateEffect : public AudioPluginInstance {
public:
    GateEffect() : AudioPluginInstance(BusesProperties().withInput("In", AudioChannelSet::stereo(), true)
        .withOutput("Out", AudioChannelSet::stereo(), true)) {}
    const String getName() const override { return "AFM Isolation Compute"; }
    void fillInPluginDescription(PluginDescription& d) const override { d = description(); }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    bool hasEditor() const override { return false; }
    AudioProcessorEditor* createEditor() override { return nullptr; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void getStateInformation(MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}
    void processBlock(AudioBuffer<float>& b, MidiBuffer&) override {
        ++calls;
        bool hasAc = true;
        for (int c = 0; c < 2; ++c) hasAc = hasAc && b.findMinMax(c, 0, b.getNumSamples()).getLength() >= 0.0005f;
        if (!hasAc) ++missingInput;
        for (int c = 0; c < b.getNumChannels(); ++c) for (int i = 0; i < b.getNumSamples(); ++i) {
            auto x = b.getSample(c, i);
            for (int op = 0; op < 16; ++op) x = x * 0.99991f + 0.00001f;
            b.setSample(c, i, x);
        }
    }
};
// This minimal proxy is deliberately restricted to the gate fixture. No product
// state/parameter/editor contract is exposed until the real-engine gate passes.
class RemotePluginInstance final : public GateEffect {
public:
    RemotePluginInstance() : slot((String("Local\\AFM-gate-") + Uuid().toString()).toWideCharPointer(), true),
        worker(File::getSpecialLocation(File::currentExecutableFile).getFullPathName().toWideCharPointer(),
            L"--plugin-host \"" + slot.name + L"\"") {
        const auto end = ticks() + fromUs(10000000);
        while (slot.s->mmcssError == -1 && ticks() < end && WaitForSingleObject(worker.process, 0) == WAIT_TIMEOUT) Sleep(1);
        check(slot.s->mmcssError == 0, "child MMCSS startup");
        std::lock_guard lock(registryMutex); processes.push_back(worker.process.h);
    }
    ~RemotePluginInstance() override {
        std::lock_guard lock(registryMutex);
        std::erase(processes, worker.process.h);
        InterlockedExchange(&slot.s->stop, 1); SetEvent(slot.request);
        // Destruction occurs after the callback has stopped, never in processBlock.
    }
    void prepareToPlay(double rate, int size) override {
        check(rate == 48000 && size <= 512, "gate supports 48k / <=512 only");
    }
    void processBlock(AudioBuffer<float>& b, MidiBuffer&) override {
        ++calls;
        bool hasAc = true;
        for (int c = 0; c < 2; ++c) hasAc = hasAc && b.findMinMax(c, 0, b.getNumSamples()).getLength() >= 0.0005f;
        if (!hasAc) ++missingInput;
        if (quarantined) { ++fallbacks; return; }
        const auto waitStart = ticks();
        const auto end = graphDeadline.load(std::memory_order_acquire);
        if (end <= ticks()) { ++fallbacks; return; }
        slot.s->frames = (uint32_t)b.getNumSamples();
        for (int c = 0; c < 2; ++c) std::memcpy(slot.s->input[c], b.getReadPointer(c), b.getNumSamples() * sizeof(float));
        const auto seq = ++sequence;
        InterlockedExchange64(&slot.s->request, seq); SetEvent(slot.request);
        bool ok = false;
        const auto spinEnd = std::min(end, ticks() + fromUs(5));
        while (ticks() < spinEnd && read(slot.s->complete) != seq) _mm_pause();
        while (ticks() < end) {
            if (read(slot.s->complete) == seq) { ok = true; break; }
            const auto left = end - ticks();
            if (left <= fromUs(150)) { _mm_pause(); continue; }
            LARGE_INTEGER due; due.QuadPart = -std::max<int64_t>(1, int64_t(micros(left - fromUs(150)) * 10));
            if (!SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) break;
            HANDLE hs[]{slot.done.h, worker.process.h, timer.h};
            auto result = WaitForMultipleObjects(3, hs, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0 + 1) { ++exits; break; }
            if (result == WAIT_FAILED) break;
        }
        const auto elapsed = ticks() - waitStart;
        waitTicks.fetch_add(elapsed, std::memory_order_relaxed); waits.fetch_add(1, std::memory_order_relaxed);
        auto old = maxWaitTicks.load(std::memory_order_relaxed);
        while (elapsed > old && !maxWaitTicks.compare_exchange_weak(old, elapsed, std::memory_order_relaxed)) {}
        if (!ok) { ++timeouts; quarantined = true; ++fallbacks; return; }
        for (int c = 0; c < 2; ++c) std::memcpy(b.getWritePointer(c), slot.s->output[c], b.getNumSamples() * sizeof(float));
    }
private:
    Slot slot;
    Child worker;
    Handle timer{CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)};
    LONG64 sequence = 0;
    bool quarantined = false;
};
}
PluginDescription description() {
    PluginDescription d;
    d.name = d.descriptiveName = "AFM Isolation Compute"; d.pluginFormatName = "VST3";
    d.fileOrIdentifier = "AFM_DEVELOPMENT_ISOLATION_COMPUTE";
    d.manufacturerName = "AI for Music"; d.version = "phase1-gate-1";
    d.uniqueId = 0x41464731; d.numInputChannels = d.numOutputChannels = 2;
    return d;
}
void install(te::Engine& engine, bool remote) {
    auto& pm = engine.getPluginManager();
    auto original = pm.createPluginInstance;
    pm.knownPluginList.addType(description());
    pm.createPluginInstance = [original, remote](const PluginDescription& d, double rate, int block, String& error)
        -> std::unique_ptr<AudioPluginInstance> {
        if (d.fileOrIdentifier != description().fileOrIdentifier) return original(d, rate, block, error);
        if (remote) return std::make_unique<RemotePluginInstance>();
        return std::make_unique<GateEffect>();
    };
}
int child(const String& name) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    Slot slot(name.toWideCharPointer(), false);
    Mmcss mmcss; InterlockedExchange(&slot.s->mmcssError, mmcss.error);
    LONG64 last = 0;
    while (!slot.s->stop) {
        auto spinEnd = ticks() + fromUs(5);
        while (read(slot.s->request) == last && ticks() < spinEnd) _mm_pause();
        if (read(slot.s->request) == last) { WaitForSingleObject(slot.request, 100); continue; }
        auto seq = read(slot.s->request);
        if (slot.s->frames > 512) return 2;
        slot.s->load = 1; synthetic(*slot.s);
        InterlockedExchange64(&slot.s->complete, seq); last = seq; SetEvent(slot.done);
    }
    return 0;
}
var resources() {
    std::lock_guard lock(registryMutex);
    int64 cpu = 0, memory = 0, cycles = 0;
    for (auto p : processes) {
        cpu += (int64)cpu100ns(p);
        ULONG64 processCycles = 0;
        check(QueryProcessCycleTime(p, &processCycles) != 0, "QueryProcessCycleTime");
        cycles += (int64)processCycles;
        PROCESS_MEMORY_COUNTERS_EX info{}; info.cb = sizeof(info);
        if (GetProcessMemoryInfo(p, (PROCESS_MEMORY_COUNTERS*)&info, sizeof(info))) memory += (int64)info.WorkingSetSize;
    }
    return object({{"maxRemoteWaitUs", micros(maxWaitTicks.load())}, {"remoteWaits", (int64)waits.load()},
        {"remoteWaitSumUs", micros(waitTicks.load())}, {"quarantinedGenerations", (int64)timeouts.load()},
        {"children", (int)processes.size()}, {"childCpuCycles", cycles}, {"childCpu100ns", cpu}, {"childWorkingSetBytes", memory}});
}
}
