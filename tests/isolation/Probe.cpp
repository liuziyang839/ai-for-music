#include "Probe.h"
#include <barrier>
#include <map>
#include <numeric>
#include <iostream>

namespace isolation {
var describeStats(std::vector<double> v, double blockUs) {
    if (v.empty()) return object({{"count", 0}});
    std::sort(v.begin(), v.end());
    auto q = [&](double p) { return v[size_t(std::ceil(p * v.size())) - 1]; };
    std::map<int64_t, int> bins; for (auto x : v) ++bins[int64_t(std::floor(x))];
    Array<var> hist; for (auto [us, n] : bins) { Array<var> pair; pair.add(var(us)); pair.add(n); hist.add(pair); }
    Array<var> worst; for (auto it = v.rbegin(); it != v.rend() && worst.size() < 32; ++it) worst.add(*it);
    return object({{"count", int64(v.size())}, {"median_us", q(.5)}, {"p99_us", q(.99)}, {"p999_us", q(.999)},
        {"max_us", v.back()}, {"over20", int64(std::count_if(v.begin(), v.end(), [&](double x) { return x > blockUs * .2; }))},
        {"over50", int64(std::count_if(v.begin(), v.end(), [&](double x) { return x > blockUs * .5; }))},
        {"histogram_floor_us", hist}, {"worst_us", worst}});
}
void serveAudio(Slot& slot, int spin, const std::function<void(Shared&)>& process) {
    Mmcss mm; InterlockedExchange(&slot.s->mmcssError, LONG(mm.error));
    SetEvent(slot.done);
    LONG64 last = 0;
    while (!InterlockedCompareExchange(&slot.s->stop, 0, 0)) {
        const auto end = ticks() + fromUs(spin);
        while (read(slot.s->request) == last && ticks() < end) _mm_pause();
        if (read(slot.s->request) == last) WaitForSingleObject(slot.request, INFINITE);
        if (InterlockedCompareExchange(&slot.s->stop, 0, 0)) break;
        const auto seq = read(slot.s->request); if (seq == last) continue;
        process(*slot.s); last = seq;
        InterlockedExchange64(&slot.s->complete, seq); SetEvent(slot.done);
    }
}
static int child(const File& config) {
    auto c = load(config); std::vector<std::unique_ptr<Slot>> slots; std::vector<std::thread> threads;
    for (auto name : *c["slots"].getArray()) slots.push_back(std::make_unique<Slot>(wide(name.toString()), false));
    // Windows limits MMCSS registrations per process (32 on this machine).
    // A multi-instance process needs a bounded pool, not one RT thread per plugin.
    const int workers = std::min(8, int(slots.size()));
    for (int worker = 0; worker < workers; ++worker) threads.emplace_back([&, worker] {
        Mmcss mm; std::vector<Slot*> assigned; std::vector<LONG64> last; std::vector<HANDLE> requests;
        for (int i = worker; i < int(slots.size()); i += workers) {
            assigned.push_back(slots[i].get()); last.push_back(0); requests.push_back(slots[i]->request.h);
            InterlockedExchange(&slots[i]->s->mmcssError, LONG(mm.error)); SetEvent(slots[i]->done);
        }
        auto spinEnd = ticks() + fromUs(int(c["spin_us"]));
        for (;;) {
            bool processed = false;
            for (size_t i = 0; i < assigned.size(); ++i) {
                auto& slot = *assigned[i];
                if (InterlockedCompareExchange(&slot.s->stop, 0, 0)) return;
                const auto seq = read(slot.s->request);
                if (seq == last[i]) continue;
                synthetic(*slot.s); last[i] = seq; InterlockedExchange64(&slot.s->complete, seq); SetEvent(slot.done); processed = true;
            }
            if (processed) { spinEnd = ticks() + fromUs(int(c["spin_us"])); continue; }
            if (ticks() < spinEnd) _mm_pause();
            else { WaitForMultipleObjects(DWORD(requests.size()), requests.data(), FALSE, INFINITE); spinEnd = ticks() + fromUs(int(c["spin_us"])); }
        }
    });
    for (auto& t : threads) t.join(); return 0;
}
struct Group {
    std::vector<std::unique_ptr<Slot>> slots;
    std::vector<std::unique_ptr<Child>> children;
    std::vector<HANDLE> processes;
    ~Group() { for (auto& s : slots) { InterlockedExchange(&s->s->stop, 1); SetEvent(s->request); }
        for (auto& p : children) WaitForSingleObject(p->process, 2000); }
};
static var benchmark(const var& c, const File& directory) {
    const int instances = c["instances"], frames = c["frames"], spin = c["spin_us"], loadValue = c["load"];
    const auto mode = c["organization"].toString(); const bool chain = mode == "chain8";
    const int endpoints = chain ? (instances + 7) / 8 : instances;
    const int workers = std::min(endpoints, std::max(1, int(c.getProperty("workers", 8))));
    const double audioSeconds = c["audio_seconds"], blockUs = frames * 1.e6 / 48000.;
    const int blocks = int(std::ceil(audioSeconds * 48000 / frames)), warmup = 64;
    Group g; const auto prefix = "Local\\AFMProbe_" + String(GetCurrentProcessId()) + "_" + Uuid().toString();
    for (int i = 0; i < endpoints; ++i) {
        auto s = std::make_unique<Slot>(wide(prefix + "_" + String(i)), true);
        s->s->frames = frames; s->s->load = loadValue; s->s->stages = chain ? std::min(8, instances - i * 8) : 1;
        for (int ch = 0; ch < 2; ++ch) for (int f = 0; f < frames; ++f) s->s->input[ch][f] = float(std::sin(f * .03) * .1);
        g.slots.push_back(std::move(s));
    }
    const int processCount = mode == "per_instance" ? endpoints : (chain ? endpoints : 1);
    for (int p = 0; p < processCount; ++p) {
        Array<var> names;
        if (processCount == 1) for (auto& s : g.slots) names.add(String(s->name.c_str()));
        else names.add(String(g.slots[p]->name.c_str()));
        auto file = directory.getChildFile("child-" + String(p) + ".json");
        save(file, object({{"slots", names}, {"spin_us", spin}}));
        g.children.push_back(std::make_unique<Child>(executable(), L"--child \"" + wide(file.getFullPathName()) + L"\""));
    }
    Array<var> childMmcss;
    for (int i = 0; i < endpoints; ++i) {
        auto proc = g.children[processCount == 1 ? 0 : i]->process.h; g.processes.push_back(proc);
        HANDLE h[] {g.slots[i]->done.h, proc};
        require(WaitForMultipleObjects(2, h, FALSE, 15000) == WAIT_OBJECT_0, "child startup");
        childMmcss.add(int(g.slots[i]->s->mmcssError));
    }
    std::barrier sync(workers + 1);
    std::vector<std::vector<double>> durations(workers);
    std::vector<int> failures(workers), mmErrors(workers);
    std::vector<double> checksums(workers);
    std::vector<std::thread> threads;
    for (int w = 0; w < workers; ++w) threads.emplace_back([&, w] {
        Mmcss mm; mmErrors[w] = int(mm.error); Waiter wait;
        float hostInput[2][512] {}, hostOutput[2][512] {};
        for (int ch = 0; ch < 2; ++ch) for (int f = 0; f < frames; ++f) hostInput[ch][f] = float(std::sin(f * .03) * .1);
        std::vector<bool> quarantined(endpoints, false);
        durations[w].reserve(size_t(blocks) * ((endpoints + workers - 1) / workers));
        for (int b = -warmup; b < blocks; ++b) {
            sync.arrive_and_wait();
            for (int i = w; i < endpoints; i += workers) {
                auto& s = *g.slots[i]; const auto seq = LONG64(b + warmup + 1); const auto start = ticks();
                if (quarantined[i]) continue;
                for (int ch = 0; ch < 2; ++ch) std::memcpy(s.s->input[ch], hostInput[ch], frames * sizeof(float));
                InterlockedExchange64(&s.s->request, seq); SetEvent(s.request);
                // Full distributions are intentionally uncensored. A 1 s watchdog
                // is an experiment guard, NOT the real-time fallback budget.
                const bool ok = wait.wait(s, g.processes[i], seq, spin, 1.e6);
                if (!ok) { ++failures[w]; quarantined[i] = true; }
                else {
                    for (int ch = 0; ch < 2; ++ch) std::memcpy(hostOutput[ch], s.s->output[ch], frames * sizeof(float));
                    checksums[w] += hostOutput[0][(b + warmup) % frames];
                }
                if (b >= 0) durations[w].push_back(micros(ticks() - start));
            }
            sync.arrive_and_wait();
        }
    });
    std::vector<double> graphs; graphs.reserve(blocks);
    auto parentStart = cpu100ns(GetCurrentProcess()); std::vector<uint64_t> childStarts;
    for (auto& p : g.children) childStarts.push_back(cpu100ns(p->process));
    const auto runStart = ticks();
    for (int b = -warmup; b < blocks; ++b) {
        const auto start = ticks(); sync.arrive_and_wait(); sync.arrive_and_wait();
        if (b >= 0) graphs.push_back(micros(ticks() - start));
    }
    const auto elapsed = micros(ticks() - runStart) / 1.e6;
    const auto parentCpu = cpu100ns(GetCurrentProcess()) - parentStart;
    Array<var> childCpu; double childSum = 0;
    for (int i = 0; i < processCount; ++i) {
        const double seconds = double(cpu100ns(g.children[i]->process) - childStarts[i]) / 1.e7;
        childSum += seconds; childCpu.add(seconds * 100 / elapsed);
    }
    for (auto& t : threads) t.join();
    std::vector<double> all; for (auto& v : durations) all.insert(all.end(), v.begin(), v.end());
    Array<var> hostMm; for (int x : mmErrors) hostMm.add(x);
    return object({{"config", c}, {"blocks", blocks}, {"endpoints", endpoints}, {"processes", processCount}, {"workers", workers},
        {"elapsed_seconds", elapsed}, {"roundtrip", describeStats(std::move(all), blockUs)}, {"graph", describeStats(std::move(graphs), blockUs)},
        {"parent_cpu_one_core_percent", parentCpu / 1.e7 * 100 / elapsed}, {"children_cpu_one_core_percent", childSum * 100 / elapsed},
        {"each_child_cpu_one_core_percent", childCpu}, {"parent_mmcss_errors", hostMm}, {"child_mmcss_errors", childMmcss},
        {"output_checksum", std::accumulate(checksums.begin(), checksums.end(), 0.)},
        {"watchdog_failures", std::accumulate(failures.begin(), failures.end(), 0)}});
}
static var faults(const File& directory) {
    Array<var> results;
    for (int frames : {64, 128, 256, 512}) for (int policy : {0, 1}) for (int fault = 1; fault <= 3; ++fault) {
        Group g; const String name = "Local\\AFMFault_" + Uuid().toString();
        g.slots.push_back(std::make_unique<Slot>(wide(name), true)); auto& s = *g.slots[0];
        Array<var> names; names.add(name); auto file = directory.getChildFile("fault-child.json");
        save(file, object({{"slots", names}, {"spin_us", 5}}));
        g.children.push_back(std::make_unique<Child>(executable(), L"--child \"" + wide(file.getFullPathName()) + L"\""));
        auto proc = g.children[0]->process.h;
        require(WaitForSingleObject(s.done, 10000) == WAIT_OBJECT_0, "fault startup");
        Mmcss mm; Waiter waiter; Array<var> calls; bool quarantined = false;
        const double budget = frames * 1.e6 / 48000 * .5;
        s.s->frames = frames; s.s->fault = fault;
        Handle faultSignal(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        std::atomic<bool> stopSupervisor {false};
        std::atomic<int64_t> terminatedAt {0};
        // Only the supervisor terminates the child; audio only quarantines + signals.
        std::thread supervisor([&] {
            WaitForSingleObject(faultSignal, INFINITE);
            if (!stopSupervisor.load()) {
                DWORD code = STILL_ACTIVE; GetExitCodeProcess(proc, &code);
                if (code == STILL_ACTIVE) TerminateProcess(proc, 0xe0000001);
                WaitForSingleObject(proc, 1000); terminatedAt.store(ticks());
            }
        });
        double detectedUs = 0; bool exitedNext = false; DWORD exitCode = STILL_ACTIVE;
        bool naturalExitAtTimeout = false; int64_t failureOnset = 0;
        for (int b = 1; b <= 80 && !quarantined; ++b) {
            const auto start = ticks(); InterlockedExchange64(&s.s->request, b); SetEvent(s.request);
            auto ok = waiter.wait(s, proc, b, policy ? int(std::ceil(budget)) : 5, budget); const auto end = ticks();
            calls.add(object({{"sequence", b}, {"ok", ok}, {"wait_us", micros(end - start)}, {"overshoot_us", std::max(0., micros(end-start)-budget)}}));
            if (!ok) {
                quarantined = true;
                const auto onset = read(s.s->entered) ? s.s->faultAt : start; failureOnset = onset;
                detectedUs = micros(end - onset);
                DWORD atTimeout = STILL_ACTIVE; GetExitCodeProcess(proc, &atTimeout); naturalExitAtTimeout = atTimeout != STILL_ACTIVE;
                SetEvent(faultSignal);
                // Simulated next block: no audio memory access or wait on quarantined slot.
                const auto next = start + fromUs(frames * 1.e6 / 48000);
                while (ticks() < next) _mm_pause();
                GetExitCodeProcess(proc, &exitCode);
                exitedNext = WaitForSingleObject(proc, 0) == WAIT_OBJECT_0 || exitCode != STILL_ACTIVE;
            }
        }
        stopSupervisor.store(true); SetEvent(faultSignal); supervisor.join();
        // Quarantined slot fallback is local only, and does not access child-owned memory.
        float fallback[2][512]; const auto fallbackStart = ticks(); std::memset(fallback, 0, sizeof(fallback));
        const auto fallbackUs = micros(ticks() - fallbackStart);
        results.add(object({{"fault", fault}, {"frames", frames}, {"policy", policy ? "bounded_spin" : "spin5_timer"},
            {"budget_us", budget}, {"calls", calls}, {"quarantined", quarantined}, {"natural_exit_at_timeout", naturalExitAtTimeout},
            {"onset_to_detection_us", detectedUs}, {"exited_next_block", exitedNext}, {"exit_code_next_block", int64(exitCode)},
            {"onset_to_supervisor_reaped_us", terminatedAt.load() && failureOnset ? micros(terminatedAt.load() - failureOnset) : 0},
            {"quarantined_next_block_local_fallback_us", fallbackUs},
            {"mmcss_error", int(mm.error)}}));
    }
    return results;
}
}
int main(int argc, char** argv) {
    using namespace isolation;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    try {
        if (argc < 3) throw std::runtime_error("usage: AFMIsolationProbe --bench|--faults|--plugins|--plugin-child|--child config.json [result.json]");
        const String mode(argv[1]); File config(String::fromUTF8(argv[2]));
        if (mode == "--burn") {
            const auto end = ticks() + fromUs(std::clamp(String(argv[2]).getIntValue(), 1, 60) * 1.e6);
            while (ticks() < end) _mm_pause(); return 0;
        }
        if (mode == "--child") return child(config);
        ScopedJuceInitialiser_GUI gui;
        if (mode == "--plugin-child") return pluginChild(config);
        var result;
        if (mode == "--bench") result = benchmark(load(config), config.getParentDirectory());
        else if (mode == "--faults") result = faults(config.getParentDirectory());
        else if (mode == "--plugins") result = pluginTest(load(config));
        else throw std::runtime_error("unknown mode");
        require(argc == 4, "result path required"); save(File(String::fromUTF8(argv[3])), result); return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << std::endl; return 1; }
}
