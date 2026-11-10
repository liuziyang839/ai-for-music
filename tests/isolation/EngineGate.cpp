#include "EngineGate.h"
#include "../../src/Commands.h"
#include "../../src/RemotePluginInstance.h"
#include "Transport.h"
#include <psapi.h>
namespace afm {
using namespace juce;
using namespace isolation;
EngineGate::EngineGate(Session& s, const File& file) : session(s), config(JSON::parse(file)) {
    require(config.isObject(), "Invalid isolation gate config");
    const int frames = (int)config["frames"], tracks = (int)config["tracks"], depth = (int)config["depth"];
    require((frames == 256 || frames == 512) && ((tracks == 35 && depth == 3) || (tracks == 100 && depth == 1)), "Invalid gate shape");
    require((double)config["seconds"] > 0 && (double)config["seconds"] <= 600, "Invalid gate duration");
    isolationGate::graphDeadline = std::numeric_limits<int64_t>::max();
    isolationGate::install(s.engine, (bool)config["remote"]);
    auto& device = s.engine.getDeviceManager().getHostedAudioDeviceInterface();
    te::HostedAudioDeviceInterface::Parameters p; p.sampleRate = 48000; p.blockSize = frames;
    p.inputNames = {"Gate left", "Gate right"}; p.useMidiDevices = false;
    device.initialise(p); device.prepareToPlay(48000, frames);
    auto source = s.root.getChildFile("gate-source.wav");
    { // Continuous deterministic source, shared by every track. No user assets.
        std::unique_ptr<OutputStream> stream = source.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
            .withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
        require(writer != nullptr, "Cannot create gate source");
        AudioBuffer<float> b(2, 48000);
        for (int i = 0; i < 48000; ++i) for (int c = 0; c < 2; ++c)
            b.setSample(c, i, 0.001f * (float)std::sin(i * MathConstants<double>::twoPi * 220 / 48000));
        for (int sec = 0; sec < 630; ++sec) require(writer->writeFromAudioSampleBuffer(b, 0, 48000), "Gate WAV write failed");
    }
    s.edit->ensureNumberOfAudioTracks(tracks);
    for (auto* track : te::getAudioTracks(*s.edit)) {
        require(track->insertWaveClip("Gate sine", source,
            {{te::TimePosition::fromSeconds(0), te::TimePosition::fromSeconds(630)}, {}}, false) != nullptr, "Gate clip failed");
        for (int k = 0; k < depth; ++k) {
            auto plugin = s.edit->getPluginCache().createNewPlugin(te::ExternalPlugin::xmlTypeName, isolationGate::description());
            require(plugin != nullptr, "Gate plugin creation failed");
            require(track->pluginList.insertPlugin(plugin->state, k) != nullptr, "Gate plugin insertion failed");
        }
    }
    prepareTrackOutputs(*s.edit);
    s.edit->initialiseAllPlugins();
    s.root.getChildFile(".runtime/gate-fixture.xml").replaceWithText(s.edit->state.toXmlString());
    startAfter = Time::getMillisecondCounterHiRes() + 1000;
    startTimer(100);
}
EngineGate::~EngineGate() { stopTimer(); stop = true; if (audio.joinable()) audio.join(); }
void EngineGate::run() {
    try {
        Mmcss mmcss;
        const int n = (int)config["frames"];
        const double period = n * 1.e6 / 48000;
        const int warmup = (int)std::ceil(3.e6 / period);
        const int count = (int)std::ceil((double)config["seconds"] * 1.e6 / period);
        std::vector<double> durations((size_t)count);
        AudioBuffer<float> b(2, n); MidiBuffer midi;
        Handle pace{CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)};
        auto& device = session.engine.getDeviceManager().getHostedAudioDeviceInterface();
        int overruns = 0, lateStarts = 0, clicks = 0, silence = 0, captured = 0, missingAc = 0, droppedPeriods = 0;
        float previous = 0;
        int64_t wallStart = 0, cpuStart = 0, childCpuStart = 0, callStart = 0, fallbackStart = 0, missingInputStart = 0;
        ULONG64 hostCyclesStart = 0;
        int64_t childCyclesStart = 0;
        int64_t next = ticks();
        int64_t peakHostMemory = 0, peakChildMemory = 0;
        auto sampleMemory = [&] {
            PROCESS_MEMORY_COUNTERS_EX info{}; info.cb = sizeof(info);
            GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&info, sizeof(info));
            peakHostMemory = std::max(peakHostMemory, (int64_t)info.WorkingSetSize);
            peakChildMemory = std::max(peakChildMemory, (int64_t)(int64)isolationGate::resources()["childWorkingSetBytes"]);
        };
        for (int i = -warmup; i < count && !stop; ++i) {
            while (ticks() < next) {
                const auto left = micros(next - ticks());
                if (left < 100) { _mm_pause(); continue; }
                LARGE_INTEGER due; due.QuadPart = -std::max<int64_t>(1, (int64_t)((left - 100) * 10));
                check(SetWaitableTimer(pace, &due, 0, nullptr, nullptr, FALSE) != 0, "pace timer");
                WaitForSingleObject(pace, INFINITE);
            }
            if (i == 0) {
                wallStart = ticks(); cpuStart = cpu100ns(GetCurrentProcess());
                QueryProcessCycleTime(GetCurrentProcess(), &hostCyclesStart);
                childCyclesStart = (int64)isolationGate::resources()["childCpuCycles"];
                childCpuStart = (int64)isolationGate::resources()["childCpu100ns"];
                missingInputStart = isolationGate::missingInput;
                callStart = isolationGate::calls; fallbackStart = isolationGate::fallbacks;
            }
            b.clear(); midi.clear();
            const auto start = ticks();
            isolationGate::graphDeadline.store(start + fromUs(period * 0.9), std::memory_order_release);
            device.processBlock(b, midi);
            const auto elapsed = micros(ticks() - start);
            if (i >= 0) {
                durations[(size_t)i] = elapsed; ++captured;
                if (elapsed > period) ++overruns;
                if (micros(start - next) > period) ++lateStarts;
                const auto* data = b.getReadPointer(0);
                // Automated discontinuity indicators, not a human listening test.
                if (std::abs(data[0] - previous) > 0.025f) ++clicks;
                for (int k = 1; k < n; ++k) if (!std::isfinite(data[k]) || std::abs(data[k] - data[k-1]) > 0.025f) ++clicks;
                const auto acRange = b.findMinMax(0, 0, n);
                if (acRange.getLength() < 0.01f) ++missingAc;
                if (b.getMagnitude(0, 0, n) < 0.0001f) ++silence;
                previous = data[n - 1];
                if (i % 1000 == 0) sampleMemory();
            } else previous = b.getSample(0, n-1);
            next += fromUs(period);
            // Do not replay a backlog of missed physical callbacks in a tight loop.
            if (ticks() > next + fromUs(period)) {
                const auto now = ticks();
                if (i >= 0) droppedPeriods += (int)((now - next) / fromUs(period));
                next = now;
            }
        }
        const auto wall = micros(ticks() - wallStart) / 1.e6;
        const auto cpu = cpu100ns(GetCurrentProcess()) - cpuStart;
        ULONG64 hostCyclesEnd = 0; QueryProcessCycleTime(GetCurrentProcess(), &hostCyclesEnd);
        auto childResources = isolationGate::resources();
        sampleMemory();
        durations.resize((size_t)captured); std::sort(durations.begin(), durations.end());
        auto quantile = [&](double q) { return durations.empty() ? 0. : durations[(size_t)std::ceil(q * durations.size()) - 1]; };
        result = object({{"remoteDiagnosticsIncludingWarmup", childResources}, {"config", config}, {"callbacks", captured}, {"wallSeconds", wall},
            {"medianUs", quantile(.5)}, {"p99Us", quantile(.99)}, {"p999Us", quantile(.999)}, {"maxUs", quantile(1)},
            {"periodUs", period}, {"overruns", overruns}, {"lateStarts", lateStarts},
            {"missingInputCalls", (int64)(isolationGate::missingInput.load() - missingInputStart)},
            {"missingAcOutputBlocks", missingAc}, {"droppedPeriods", droppedPeriods},
            {"discontinuities", clicks}, {"silentBlocks", silence}, {"mmcssError", (int)mmcss.error},
            {"calls", (int64)(isolationGate::calls.load() - callStart)},
            {"fallbacks", (int64)(isolationGate::fallbacks.load() - fallbackStart)},
            {"totalFallbacks", (int64)isolationGate::fallbacks.load()}, {"processExits", (int64)isolationGate::exits.load()},
            {"hostCpuCycles", (int64)(hostCyclesEnd - hostCyclesStart)},
            {"childCpuCycles", (int64)childResources["childCpuCycles"] - childCyclesStart},
            {"hostCpuPercent", cpu / (wall * 1.e5)},
            {"childCpuPercent", ((int64)childResources["childCpu100ns"] - childCpuStart) / (wall * 1.e5)},
            {"peakHostWorkingSetBytes", (int64)peakHostMemory}, {"peakChildWorkingSetBytes", (int64)peakChildMemory},
            {"children", childResources["children"]}});
    } catch (const std::exception& ex) { result = object({{"error", ex.what()}}); }
    done.store(true, std::memory_order_release);
}
void EngineGate::timerCallback() {
    if (!audio.joinable()) {
        if (session.edit->isLoading() || Time::getMillisecondCounterHiRes() < startAfter) return;
        session.engine.getDeviceManager().dispatchPendingUpdates();
        session.edit->getTransport().freePlaybackContext();
        session.edit->getTransport().ensureContextAllocated();
        session.edit->getTransport().play(false);
        audio = std::thread([this] { run(); });
        return;
    }
    if (!done.load(std::memory_order_acquire)) return;
    stopTimer();
    session.root.getChildFile(".runtime/isolation-gate-result.json").replaceWithText(JSON::toString(result));
    JUCEApplication::getInstance()->quit();
}
}


