#include "RemotePluginInstance.h"
#include "RemotePluginRecovery.h"
#include "PluginHostTransport.h"
#include "PluginArchitecture.h"
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <thread>

namespace afm::remotePlugin {
using namespace juce;
using namespace ipc;
namespace {
File runtimeRoot;
std::atomic<int64_t> deadline{0};
std::atomic<bool> recordingActive{false};
std::atomic<Shared*> childCrashDiagnostics{nullptr};
LONG WINAPI childExceptionFilter(EXCEPTION_POINTERS* exception) noexcept {
    if (auto* diagnostics = childCrashDiagnostics.load(); diagnostics && exception && exception->ExceptionRecord) {
        HMODULE module = nullptr;
        const auto address = exception->ExceptionRecord->ExceptionAddress;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              (LPCWSTR)address, &module)) {
            GetModuleFileNameA(module, diagnostics->audioError, (DWORD)sizeof(diagnostics->audioError));
            diagnostics->audioError[sizeof(diagnostics->audioError) - 1] = 0;
            InterlockedExchange64(&diagnostics->exceptionOffset, (LONG64)((uintptr_t)address - (uintptr_t)module));
            InterlockedExchange(&diagnostics->audioErrorReady, 1);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
// A seqlock-like processing barrier: bit 0 is control ownership; audio readers
// increment by two. Control never waits while holding the JUCE message thread.
struct Recovery { MemoryBlock state; std::vector<float> parameters; };
std::atomic<uint64_t> recoveryIdentity{1}, exportIdentity{1};
struct RecoveryStore {
    const uint64_t identity = recoveryIdentity.fetch_add(1);
    std::mutex mutex;
    std::shared_ptr<const Recovery> cache = std::make_shared<Recovery>(), previous;
    bool accepted = false;
    String checkpointError;
};
struct ExportPin;
struct ExportRegistry {
    std::mutex mutex;
    std::map<uint64_t, std::vector<std::pair<uint64_t, std::weak_ptr<ExportPin>>>> entries;
};
struct ExportPin {
    std::shared_ptr<RecoveryStore> store;
    std::shared_ptr<const Recovery> point;
    std::shared_ptr<ExportRegistry> registry;
    const uint64_t identity = exportIdentity.fetch_add(1);
    ~ExportPin() {
        if (!registry || !store) return;
        std::lock_guard lock(registry->mutex);
        auto it = registry->entries.find(store->identity);
        if (it == registry->entries.end()) return;
        std::erase_if(it->second, [this](const auto& entry) { return entry.first == identity; });
        if (it->second.empty()) registry->entries.erase(it);
    }
};
std::shared_ptr<ExportRegistry> exportRegistry() {
    thread_local auto registry = std::make_shared<ExportRegistry>(); return registry;
}
std::shared_ptr<const Recovery> latestRecovery(const std::shared_ptr<RecoveryStore>& store) {
    std::lock_guard lock(store->mutex); return store->cache;
}
std::shared_ptr<const Recovery> exportedRecovery(const std::shared_ptr<RecoveryStore>& store) {
    auto registry = exportRegistry(); std::shared_ptr<ExportPin> pin;
    {
        std::lock_guard lock(registry->mutex);
        if (auto it = registry->entries.find(store->identity); it != registry->entries.end())
            for (auto entry = it->second.rbegin(); entry != it->second.rend(); ++entry) if ((pin = entry->second.lock())) break;
    }
    return pin ? pin->point : latestRecovery(store);
}
struct NativeStateRejected : std::runtime_error { using std::runtime_error::runtime_error; };
struct Generation {
    Mapping mapping;
    File config;
    std::unique_ptr<Child> child;
    Handle timer{CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)};
    LONG64 sequence = 0, controlSequence = 0;
    uint64_t number;
    DWORD pid = 0;
    std::atomic<int> fault{0}; // 1 = process exit, 2 = timeout, 3 = rejected state
    std::atomic_flag audioOwned = ATOMIC_FLAG_INIT;
    bool reaped = false; // written by supervisor; active readers protected by barrier
    bool validator = false;
    DWORD terminationError = 0, lastTerminationWait = WAIT_TIMEOUT;
    Generation(const PluginDescription& d, double rate, int block, uint64_t n)
        : mapping((String("Local\\AFM-product-") + Uuid().toString()).toWideCharPointer(), true), number(n) {
        auto dir = runtimeRoot.exists() ? runtimeRoot : File::getSpecialLocation(File::tempDirectory).getChildFile("AIForMusic-remote");
        dir.createDirectory();
        config = dir.getChildFile("plugin-" + Uuid().toString() + ".xml");
        XmlElement xml("RemotePlugin");
        xml.setAttribute("mapping", String(mapping.name.c_str())); xml.setAttribute("sampleRate", rate); xml.setAttribute("blockSize", block);
        xml.addChildElement(d.createXml().release());
        if (!xml.writeTo(config)) throw std::runtime_error("Cannot write remote plugin configuration");
        mapping.s->sampleRate = rate; mapping.s->blockSize = block;
        child = std::make_unique<Child>(File::getSpecialLocation(File::currentExecutableFile).getFullPathName().toWideCharPointer(),
            (String("--plugin-host --remote \"") + config.getFullPathName() + "\"").toWideCharPointer());
        pid = GetProcessId(child->process);
    }
    ~Generation() { config.deleteFile(); }
    bool tryReap() noexcept {
        if (!child || reaped) return true;
        InterlockedExchange(&mapping.s->stop, 1); SetEvent(mapping.request);
        // Only called by the control/supervisor worker, never processBlock.
        lastTerminationWait = WaitForSingleObject(child->process, 100);
        if (lastTerminationWait != WAIT_OBJECT_0) {
            if (lastTerminationWait == WAIT_FAILED) { terminationError = GetLastError(); return false; }
            if (!TerminateJobObject(child->job, 0xAF01)) {
                terminationError = GetLastError();
                lastTerminationWait = WaitForSingleObject(child->process, 0);
                if (lastTerminationWait != WAIT_OBJECT_0) return false;
            } else lastTerminationWait = WaitForSingleObject(child->process, 5000);
        }
        if (lastTerminationWait != WAIT_OBJECT_0) {
            terminationError = lastTerminationWait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
            return false;
        }
        reaped = true; terminationError = 0;
        // Mapping destruction is separately protected by the proxy's reader
        // barrier, and is performed only on this supervisor worker.
        return true;
    }
};
class Proxy;
struct RemoteParameter final : HostedAudioProcessorParameter {
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    Proxy& proxy;
    int index;
    String id, name, label;
    float defaultValue = 0;
    int steps = 0, category = 0;
    bool discrete = false, boolean = false, automatable = true, inverted = false, meta = false;
    std::atomic<uint64_t> current{0};
    std::atomic<float> coherent{0};
    uint32_t childRevision = 0;
    inline static thread_local const RemoteParameter* delivering = nullptr;
    inline static thread_local float deliveredValue = 0;
    std::atomic<bool> notify{false};
    StringArray valueStrings;
    RemoteParameter(Proxy& p, int i, const var& data);
    String getParameterID() const override { return id; }
    float getValue() const override;
    void setValue(float) override;
    bool setHostValue(float);
    float getDefaultValue() const override { return defaultValue; }
    String getName(int max) const override { return name.substring(0, max); }
    String getLabel() const override { return label; }
    int getNumSteps() const override { return steps; }
    bool isDiscrete() const override { return discrete; }
    bool isBoolean() const override { return boolean; }
    bool isAutomatable() const override { return automatable; }
    bool isOrientationInverted() const override { return inverted; }
    bool isMetaParameter() const override { return meta; }
    Category getCategory() const override { return (Category)category; }
    String getText(float, int) const override;
    float getValueForText(const String&) const override;
    StringArray getAllValueStrings() const override { return valueStrings; }
};

class Proxy final : public AudioPluginInstance, private AsyncUpdater {
public:
    PluginDescription description;
    std::atomic<Generation*> active{nullptr};
    std::unique_ptr<Generation> generation; // owned and retired by supervisor only
    std::unique_ptr<Generation> pendingReap; // at most one unpublished failed candidate
    int64_t nextPendingReapAttempt = 0;
    std::atomic<uint32_t> barrier{0};
    std::atomic<int> state{3}, crashes{0}; // 0 running, 1 crashed, 2 unresponsive, 3 loading
    std::atomic<bool> exiting{false};
    std::atomic<int> editorState{0};
    std::atomic<bool> recording{false};
    std::atomic<int> reportedLatency{0};
    std::atomic<uint64_t> generationNumber{0};
    std::atomic<DWORD> recoveryExitCode{STILL_ACTIVE};
    std::atomic<bool> recoveryFailed{false};
    std::atomic<DWORD> cachedPid{0}, cachedExitCode{STILL_ACTIVE};
    std::atomic<int> cachedMmcssError{-1}, cachedFault{0};
    std::atomic<DWORD> lastFaultPid{0}, lastFaultExitCode{STILL_ACTIVE};
    std::atomic<uint64_t> lastFaultGeneration{0};
    std::atomic<int> lastFaultReason{0};
    std::atomic<int> terminationPending{0};
    std::atomic<DWORD> terminationError{0}, terminationPid{0}, terminationWait{WAIT_OBJECT_0};
    std::atomic<int64_t> concurrentCalls{0}, lastRequest{0}, lastEntered{0}, lastComplete{0};
    std::atomic<int64_t> lastWaitTicks{0}, lastBudgetTicks{0}, lastEntryBudgetTicks{0}, lastChildTicks{0};
    std::atomic<int> lastChildStage{0};
    double rate;
    int block;
    bool midiIn = false, midiOut = false;
    double tail = 0;
    StringArray programs;
    std::atomic<int> program{0};
    std::shared_ptr<RecoveryStore> recovery = std::make_shared<RecoveryStore>();
    std::mutex queueMutex;
    std::condition_variable wake;
    std::deque<std::function<void()>> queue;
    std::thread supervisor;
    std::atomic<bool> displayDirty{false};
    String lastError;
    Proxy(const PluginDescription& d, double r, int b) : AudioPluginInstance(buses(d)), description(d), rate(r), block(b) {
        supervisor = std::thread([this] { supervise(); });
    }
    static BusesProperties buses(const PluginDescription& d) {
        BusesProperties p;
        if (!d.isInstrument) p = p.withInput("Input", AudioChannelSet::stereo(), true);
        return p.withOutput("Output", AudioChannelSet::stereo(), true);
    }
    ~Proxy() override {
        exiting = true; wake.notify_all();
        cancelPendingUpdate();
        if (supervisor.joinable()) {
            // Keep messages flowing: child editor teardown can synchronously send
            // owner-window messages to this thread.
            while (!workerExited.load()) pump(5);
            supervisor.join();
        }
        // A worker may have passed its notification check just before exiting
        // was set. Remove any such final post before member/base destruction.
        cancelPendingUpdate();
    }
    std::atomic<bool> workerExited{false};
    static void pump(int ms) {
        if (MessageManager::getInstance()->isThisTheMessageThread()) MessageManager::getInstance()->runDispatchLoopUntil(ms);
        else Sleep((DWORD)ms);
    }
    bool sync(std::function<void()> fn, String& error) {
        auto done = std::make_shared<std::promise<String>>(); auto result = done->get_future();
        { std::lock_guard lock(queueMutex);
          if (exiting) { error = "Remote plugin is closing"; return false; }
          if (queue.size() >= 32) { error = "Remote plugin control queue is full"; return false; }
          queue.push_back([fn = std::move(fn), done] { try { fn(); done->set_value({}); } catch (const std::exception& e) { done->set_value(e.what()); } catch (...) { done->set_value("Remote plugin control failed"); } }); }
        wake.notify_one();
        while (result.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) pump(2);
        error = result.get(); return error.isEmpty();
    }
    void async(std::function<void()> fn) {
        { std::lock_guard lock(queueMutex); if (!exiting && queue.size() < 32) queue.push_back(std::move(fn)); }
        wake.notify_one();
    }
    void lockProcessing() {
        const auto end = ticks() + fromUs(30000000);
        // Block new readers first, then drain existing audio/status/GUI readers.
        // There is exactly one control writer: the supervisor worker.
        barrier.fetch_or(1, std::memory_order_acq_rel);
        while (barrier.load(std::memory_order_acquire) != 1) {
            if (ticks() > end) { barrier.fetch_and(~uint32_t(1), std::memory_order_release); throw std::runtime_error("Remote processing barrier timed out"); }
            Sleep(1);
        }
    }
    struct Barrier { Proxy& p; explicit Barrier(Proxy& v) : p(v) { p.lockProcessing(); } ~Barrier() { p.barrier.store(0, std::memory_order_release); } };
    bool entered() {
        auto v = barrier.load(std::memory_order_relaxed);
        for (;;) { if (v & 1) return false; if (barrier.compare_exchange_weak(v, v + 2, std::memory_order_acquire)) return true; }
    }
    struct ReadGuard {
        Proxy& p;
        const bool held;
        explicit ReadGuard(Proxy& v) : p(v), held(v.entered()) {}
        ~ReadGuard() { if (held) p.barrier.fetch_sub(2, std::memory_order_release); }
        explicit operator bool() const { return held; }
    };
    void cacheIdentity(Generation& g) {
        cachedPid = g.pid;
        cachedMmcssError = read32(g.mapping.s->mmcssError);
        DWORD exitCode = STILL_ACTIVE; GetExitCodeProcess(g.child->process, &exitCode); cachedExitCode = exitCode;
        if (g.reaped && exitCode != STILL_ACTIVE && exitCode != 0 && exitCode != 0xAF01) {
            int timeout = 2;
            if (g.fault.compare_exchange_strong(timeout, 1) && !g.validator) {
                int unresponsive = 2; state.compare_exchange_strong(unresponsive, 1);
            }
        }
        cachedFault = g.fault.load();
        if (g.fault.load()) { lastFaultPid = cachedPid.load(); lastFaultExitCode = exitCode; lastFaultGeneration = g.number; lastFaultReason = g.fault.load(); }
        if (!g.fault.load()) reportedLatency = read32(g.mapping.s->latency);
    }
    void updateTerminationStatus() noexcept {
        auto* failed = pendingReap ? pendingReap.get()
            : generation && !generation->reaped && generation->terminationError ? generation.get() : nullptr;
        terminationPending = failed ? (pendingReap ? 1 : 0) + (generation && !generation->reaped && generation->terminationError ? 1 : 0) : 0;
        terminationError = failed ? failed->terminationError : 0;
        terminationPid = failed ? failed->pid : 0;
        terminationWait = failed ? failed->lastTerminationWait : WAIT_OBJECT_0;
    }
    bool retryPendingReap() {
        if (!pendingReap) return true;
        if (!pendingReap->tryReap()) {
            nextPendingReapAttempt = ticks() + fromUs(1000000); updateTerminationStatus(); return false;
        }
        if (lastFaultPid.load() == pendingReap->pid) {
            DWORD code = STILL_ACTIVE; GetExitCodeProcess(pendingReap->child->process, &code); lastFaultExitCode = code;
        }
        pendingReap.reset(); updateTerminationStatus(); changed(); return true;
    }
    void retainFailedCandidate(std::unique_ptr<Generation>& g) {
        if (!g) return;
        if (!g->reaped && (g->terminationError != 0 || !g->tryReap())) {
            // launch() admits no new candidate until this fixed slot drains.
            jassert(pendingReap == nullptr);
            pendingReap = std::move(g); nextPendingReapAttempt = ticks() + fromUs(1000000);
        }
        updateTerminationStatus();
    }
    void changed() { if (exiting.load(std::memory_order_acquire)) return; displayDirty = true; triggerAsyncUpdate(); }
    void markFault(Generation& g, int why) {
        int expected = 0;
        if (g.fault.compare_exchange_strong(expected, why)) {
            if (g.validator) return; // checkpoint helper failure is not a live-source fault
            cachedFault = why; lastFaultPid = g.pid; lastFaultGeneration = g.number; lastFaultReason = why;
            lastFaultExitCode = STILL_ACTIVE;
            state.store(why == 1 ? 1 : 2); crashes.fetch_add(1);
            // No locks, destruction, notifications, or cleanup here. Supervisor
            // rolls parameters back and sends listener notifications.
        }
    }
    MemoryBlock control(Generation& g, Command command, const MemoryBlock& payload = {}, int timeoutMs = 30000) {
        if (g.fault.load() || payload.getSize() > controlBytes) throw std::runtime_error("Remote generation unavailable or state exceeds 64 MiB");
        auto& s = *g.mapping.s;
        if (payload.getSize()) std::memcpy(g.mapping.control, payload.getData(), payload.getSize());
        s.command = (uint32_t)command; s.controlSize = (uint32_t)payload.getSize(); s.controlError = 0;
        const auto seq = ++g.controlSequence;
        InterlockedExchange64(&s.controlRequest, seq); SetEvent(g.mapping.controlRequest);
        const auto end = ticks() + fromUs(timeoutMs * 1000.0);
        while (read(s.controlComplete) != seq) {
            if (exiting.load()) throw std::runtime_error("Remote plugin is closing");
            if (g.validator) if (auto* source = active.load(); source && source->fault.load())
                throw std::runtime_error("Source plugin faulted while checkpoint validation was pending");
            if (g.fault.load()) throw std::runtime_error("Remote generation was quarantined during control request");
            if (WaitForSingleObject(g.child->process, 0) == WAIT_OBJECT_0) {
                DWORD code = 0; GetExitCodeProcess(g.child->process, &code);
                markFault(g, 1);
                throw std::runtime_error(("Plugin process exited during control request (command=" + String((int)command)
                    + ", exit=0x" + String::toHexString((int64)code) + ", audioStage=" + String(read32(s.audioStage))
                    + ", controlStage=" + String(read32(s.controlStage)) + ", parameter=" + String(read32(s.controlParameter))
                    + ", channels=" + String((int)s.nativeInputChannels) + "/" + String((int)s.nativeOutputChannels)
                    + ", originalChannels=" + String((int)s.originalInputChannels) + "/" + String((int)s.originalOutputChannels)
                    + (read32(s.audioErrorReady) ? ", module=" + String::fromUTF8(s.audioError) + "+0x" + String::toHexString(read(s.exceptionOffset)) : String()) + ")").toStdString());
            }
            if (ticks() > end) { markFault(g, 2); throw std::runtime_error("Plugin control request timed out"); }
            WaitForSingleObject(g.mapping.controlDone, 10);
        }
        if (s.responseSize > controlBytes) throw std::runtime_error("Invalid remote control response");
        if (s.controlError) {
            if (command == Command::snapshot) markFault(g, s.controlError == 2 ? 2 : 3);
            if (g.validator && command == Command::restore && s.controlError == 3)
                throw NativeStateRejected(String::fromUTF8((const char*)g.mapping.control, (int)s.responseSize).toStdString());
            throw std::runtime_error(String::fromUTF8((const char*)g.mapping.control, (int)s.responseSize).toStdString());
        }
        return MemoryBlock(g.mapping.control, s.responseSize);
    }
    std::unique_ptr<Generation> launch(uint64_t number, bool validator = false) {
        if (!retryPendingReap()) throw std::runtime_error("Previous plugin child has not exited; background termination retry is pending");
        auto g = std::make_unique<Generation>(description, rate, block, number);
        g->validator = validator;
        try {
            const auto end = ticks() + fromUs(120000000);
            while (!read32(g->mapping.s->ready)) {
                if (exiting.load()) throw std::runtime_error("Remote plugin is closing");
                if (WaitForSingleObject(g->child->process, 0) == WAIT_OBJECT_0) throw std::runtime_error("Plugin process exited while loading");
                if (ticks() > end) throw std::runtime_error("Plugin loading timed out");
                Sleep(2);
            }
            if (read32(g->mapping.s->ready) != 1) throw std::runtime_error(String::fromUTF8((const char*)g->mapping.control).toStdString());
            if (read32(g->mapping.s->mmcssError) != 0) throw std::runtime_error("Plugin audio worker MMCSS registration failed: " + std::to_string(read32(g->mapping.s->mmcssError)));
        } catch (...) {
            retainFailedCandidate(g); throw;
        }
        return g;
    }
    void initialise() {
        auto g = launch(1);
        auto metadata = control(*g, Command::describe);
        auto json = JSON::parse(String::fromUTF8((const char*)metadata.getData(), (int)metadata.getSize()));
        midiIn = (bool)json["midiIn"]; midiOut = false; tail = (double)json["tail"];
        if (auto* list = json["programs"].getArray()) for (const auto& v : *list) programs.add(v.toString());
        if (auto* list = json["parameters"].getArray()) for (int i = 0; i < list->size(); ++i) addHostedParameter(std::make_unique<RemoteParameter>(*this, i, list->getReference(i)));
        generationNumber = g->number; cacheIdentity(*g); generation = std::move(g); active = generation.get();
        capture(true); state = 0; changed();
    }
    Recovery decodeSnapshot(const MemoryBlock& bytes) {
        MemoryInputStream stream(bytes, false);
        auto count = stream.readInt(); auto size = stream.readInt64();
        if (count != getParameters().size() || size < 0 || (uint64_t)size > bytes.getSize() || stream.getNumBytesRemaining() != count * 4 + size)
            throw std::runtime_error("Malformed remote recovery snapshot");
        Recovery result; result.parameters.resize(count);
        for (auto& v : result.parameters) { v = stream.readFloat(); if (!std::isfinite(v)) throw std::runtime_error("Invalid recovery parameter"); }
        result.state.setSize((size_t)size); stream.read(result.state.getData(), (int)size); return result;
    }
    MemoryBlock encodeSnapshot(const Recovery& r) {
        MemoryOutputStream stream;
        stream.writeInt((int)r.parameters.size()); stream.writeInt64((int64)r.state.getSize());
        for (auto v : r.parameters) stream.writeFloat(v);
        stream.write(r.state.getData(), r.state.getSize()); return stream.getMemoryBlock();
    }
    void adopt(const Recovery& r, bool updateCurrent = true) {
        if (r.parameters.size() != (size_t)getParameters().size()) return;
        for (int i = 0; i < getParameters().size(); ++i) {
            auto* p = static_cast<RemoteParameter*>(getParameters()[i]);
            p->coherent = r.parameters[i];
            if (updateCurrent && p->setHostValue(r.parameters[i])) p->notify = true;
        }
    }
    void publishParameters(Generation& g) {
        for (int i = 0; i < getParameters().size(); ++i) {
            auto* p = static_cast<RemoteParameter*>(getParameters()[i]); auto& dest = g.mapping.s->parameters[i];
            InterlockedExchange64(&dest.hostState, (LONG64)p->current.load(std::memory_order_acquire));
        }
    }
    void checkpointError(const String& error) {
        { std::lock_guard lock(recovery->mutex); recovery->checkpointError = error; } changed();
    }
    void acceptRecovery(Recovery next, bool updateCurrent) {
        auto point = std::make_shared<const Recovery>(std::move(next));
        {
            std::lock_guard lock(recovery->mutex);
            if (recovery->accepted && (point->state != recovery->cache->state || point->parameters != recovery->cache->parameters)) recovery->previous = recovery->cache;
            recovery->cache = point; recovery->accepted = true; recovery->checkpointError.clear();
        }
        adopt(*point, updateCurrent); changed();
    }
    void capture(bool initial = false) {
        // The host policy also covers disabled/suspended nodes that receive no
        // processBlock updates and therefore have a stale local playhead flag.
        if (!initial && recordingActive.load(std::memory_order_acquire)) return;
        auto* g = active.load(); if (!g || g->reaped || g->fault.load()) return;
        Recovery next;
        {
            Barrier lock(*this);
            publishParameters(*g);
            next = decodeSnapshot(control(*g, Command::snapshot));
        }
        // The source is free to continue processing while a second unpublished
        // child validates this exact immutable checkpoint.
        bool knownBlob = false;
        { std::lock_guard lock(recovery->mutex); knownBlob = recovery->accepted && next.state == recovery->cache->state; }
        if (!knownBlob) {
            std::unique_ptr<Generation> validator;
            try {
                validator = launch(generationNumber.load() + 1, true);
                control(*validator, Command::restore, encodeSnapshot(next), 60000);
                // Never snapshot/re-serialize the validator or restore the live
                // source. The original captured bytes are the accepted bytes.
                if (!validator->tryReap()) {
                    retainFailedCandidate(validator);
                    throw std::runtime_error("Checkpoint validator termination is pending");
                }
            } catch (const NativeStateRejected& e) {
                if (validator) retainFailedCandidate(validator);
                markFault(*g, 3); checkpointError("Native checkpoint rejected: " + String(e.what())); throw;
            } catch (const std::exception& e) {
                if (validator) retainFailedCandidate(validator);
                checkpointError("Checkpoint validation unavailable: " + String(e.what())); throw;
            }
        }
        if (g->fault.load() || (!initial && recordingActive.load())) return;
        acceptRecovery(std::move(next), initial);
    }
    bool restart(String& error) {
        return sync([this] {
            Barrier lock(*this);
            if (!retryPendingReap()) throw std::runtime_error("Previous plugin child termination is still pending");
            state = 3; changed();
            auto* old = active.load(); if (old) {
                if (!old->tryReap()) { markFault(*old, 2); state = 2; updateTerminationStatus(); changed(); throw std::runtime_error("Plugin child has not exited; background termination retry is pending"); }
                cacheIdentity(*old); updateTerminationStatus();
            }
            std::shared_ptr<const Recovery> current, fallback;
            { std::lock_guard l(recovery->mutex); current = recovery->cache; fallback = recovery->previous; }
            String firstFailure;
            for (int attempt = 0; attempt < 2; ++attempt) {
                if (attempt && !fallback) break;
                std::unique_ptr<Generation> g;
                try {
                    g = launch(generationNumber.load() + 1);
                    generationNumber = g->number;
                    auto restore = attempt ? fallback : current;
                    control(*g, Command::restore, encodeSnapshot(*restore), 60000);
                    auto verified = decodeSnapshot(control(*g, Command::snapshot));
                    verified.state = restore->state;
                    acceptRecovery(std::move(verified), true); publishParameters(*g);
                    auto retired = std::move(generation);
                    generation = std::move(g);
                    for (auto* parameter : getParameters()) {
                        auto* p = static_cast<RemoteParameter*>(parameter); p->childRevision = 0;
                    }
                    generationNumber = generation->number; cacheIdentity(*generation); active = generation.get();
                    // Every raw-pointer reader is excluded by Barrier. The old
                    // child has exited and its slot can now be recycled safely.
                    retired.reset();
                    state = 0; recoveryFailed = false; lastError.clear(); changed(); return;
                } catch (const std::exception& e) {
                    firstFailure = e.what();
                    // Loading/restoring can fail before a replacement becomes
                    // the active audio generation. Count it as well, otherwise
                    // the host's run-wide automatic recovery cap cannot work.
                    if (!g || g->fault.load() == 0) crashes.fetch_add(1);
                    DWORD code = STILL_ACTIVE;
                    if (g) {
                        const auto stopped = g->tryReap(); GetExitCodeProcess(g->child->process, &code); if (g->fault.load()) lastFaultExitCode = code;
                        if (!stopped) retainFailedCandidate(g);
                    }
                    recoveryExitCode = code; recoveryFailed = true;
                    if (pendingReap) break;
                }
            }
            state = 1; lastError = firstFailure; changed(); throw std::runtime_error(firstFailure.toStdString());
        }, error);
    }
    void supervise() {
        while (!exiting) {
            if (pendingReap && ticks() >= nextPendingReapAttempt) retryPendingReap();
            std::function<void()> work;
            { std::unique_lock lock(queueMutex); wake.wait_for(lock, std::chrono::milliseconds(10), [this] { return exiting || !queue.empty(); });
              if (!queue.empty()) { work = std::move(queue.front()); queue.pop_front(); } }
            if (work) { try { work(); } catch (const std::exception& e) { lastError = e.what(); changed(); } catch (...) {} }
            auto* g = active.load();
            if (!g) continue;
            if (!g->reaped && !g->fault.load() && WaitForSingleObject(g->child->process, 0) == WAIT_OBJECT_0) markFault(*g, 1);
            if (g->fault.load() && !g->reaped) {
                try { Barrier lock(*this); adopt(*latestRecovery(recovery)); g->tryReap(); cacheIdentity(*g); updateTerminationStatus(); changed(); }
                catch (...) {}
            }
            if (!g->reaped && !g->fault.load()) {
                bool dirty = false, display = false;
                for (int i = 0; i < getParameters().size(); ++i) {
                    auto* p = static_cast<RemoteParameter*>(getParameters()[i]); auto& s = g->mapping.s->parameters[i];
                    auto revision = (uint32_t)read32(s.childVersion);
                    if (revision != p->childRevision) {
                        const auto updated = (uint64_t)read(s.childState);
                        auto expected = p->current.load(std::memory_order_acquire);
                        // CAS makes the revision check and value adoption one
                        // operation. An intervening host edit always wins.
                        p->childRevision = revision;
                        if (parameterRevision(updated) == parameterRevision(expected)
                            && parameterValue(updated) != parameterValue(expected)
                            && p->current.compare_exchange_strong(expected, updated)) {
                            p->notify = true; dirty = true;
                        }
                    }
                }
                if (read(g->mapping.s->parameterEventWrite) != read(g->mapping.s->parameterEventRead)) dirty = true;
                auto lat = read32(g->mapping.s->latency), ed = read32(g->mapping.s->editorOpen);
                if (reportedLatency.exchange(lat) != lat) display = true;
                if (editorState.exchange(ed) != ed) { display = true; if (!ed && !recording.load() && !recordingActive.load()) { try { capture(); } catch (...) {} } }
                if (display) changed();
                else if (dirty) triggerAsyncUpdate();
            }
        }
        // Audio requests are bounded, so an exiting proxy can wait here without
        // imposing any cleanup work on the audio callback.
        barrier.fetch_or(1, std::memory_order_acq_rel);
        while (barrier.load() != 1) Sleep(1);
        active = nullptr;
        // In the exceptional OS termination-failure case retain both fixed
        // owners and retry in background. The destructor continues pumping GUI;
        // neither mapping nor process handles are released before confirmed exit.
        while (generation || pendingReap) {
            if (generation && generation->tryReap()) generation.reset();
            if (pendingReap && pendingReap->tryReap()) pendingReap.reset();
            updateTerminationStatus();
            if (generation || pendingReap) Sleep(100);
        }
        workerExited = true;
    }
    void handleAsyncUpdate() override {
        if (exiting.load(std::memory_order_acquire)) return;
        setLatencySamples(reportedLatency.load());
        struct Notice { RemoteParameter* parameter; float value; };
        std::vector<Notice> notices;
        std::vector<ParameterEvent> events;
        std::set<int> eventParameters;
        uint64_t observedGeneration = 0;
        int64_t dropped = 0;
        {
            ReadGuard guard(*this);
            auto* g = guard ? active.load(std::memory_order_acquire) : nullptr;
            if (g && !g->fault.load()) {
                observedGeneration = g->number;
                auto& shared = *g->mapping.s;
                dropped = read(shared.parameterEventsDropped);
                if (guiGeneration != observedGeneration) nextGestureDispatch = 0;
                const bool pending = read(shared.parameterEventWrite) != read(shared.parameterEventRead);
                if (pending && !nextGestureDispatch)
                    nextGestureDispatch = Time::getMillisecondCounterHiRes() + gestureDispatchDelayMs;
                if (pending && (flushingGestures || Time::getMillisecondCounterHiRes() >= nextGestureDispatch)) {
                    ParameterEvent event;
                    while (events.size() < parameterEventCapacity && popParameterEvent(shared, event)) {
                        if (event.index >= (uint32_t)getParameters().size()) continue;
                        InterlockedDecrement(&shared.parameters[event.index].eventsPending);
                        events.push_back(event);
                        eventParameters.insert((int)event.index);
                    }
                    nextGestureDispatch = 0;
                }
                for (auto* parameter : getParameters()) {
                    auto* p = static_cast<RemoteParameter*>(parameter);
                    auto& source = shared.parameters[p->index];
                    const bool changed = p->notify.exchange(false);
                    if (changed && !read32(source.eventsPending) && !read32(source.gesture) && !guiGestureActive[p->index]
                        && !eventParameters.contains(p->index)) notices.push_back({p, p->getValue()});
                    // Close an interrupted gesture after a bounded-queue overflow.
                    // The drop counter remains visible to verification/diagnostics.
                    if (dropped != guiEventDrops && guiGestureActive[p->index] && !read32(source.gesture))
                        events.push_back({(uint32_t)p->index, ParameterEventType::end, p->getValue(), -1});
                }
            }
        }
        // Release the generation reader before calling listeners, which can
        // synchronously request control work or replace the native instance.
        if (guiGeneration != observedGeneration) {
            for (auto* parameter : getParameters()) if (guiGestureActive[parameter->getParameterIndex()]) {
                guiGestureActive[parameter->getParameterIndex()] = false;
                parameter->endChangeGesture();
            }
            guiGeneration = observedGeneration;
        }
        guiEventDrops = dropped;
        // Expose historical values only to synchronous listeners. The latest
        // revision-protected parameter state remains owned by the supervisor,
        // and recording a delayed event never echoes its old value to the child.
        for (auto event : events) {
            auto* p = static_cast<RemoteParameter*>(getParameters()[(int)event.index]);
            auto& touching = guiGestureActive[event.index];
            if (event.type == ParameterEventType::hold && !touching) continue;
            if (event.type == ParameterEventType::hold) event.value = guiGestureValue[event.index];
            else guiGestureValue[event.index] = event.value;
            const ScopedValueSetter<const RemoteParameter*> parameterScope(RemoteParameter::delivering, p);
            const ScopedValueSetter<float> valueScope(RemoteParameter::deliveredValue, event.value);
            std::optional<te::AutomatableParameter::NativeEdit> source;
            if (event.seconds >= 0) source = te::AutomatableParameter::NativeEdit{
                event.seconds, event.type != ParameterEventType::hold, true};
            const ScopedValueSetter<std::optional<te::AutomatableParameter::NativeEdit>> timeScope(
                te::AutomatableParameter::nativeEdit, source);
            if (gestureDeliveryTrace.isNotEmpty() && event.type != ParameterEventType::hold) {
                double arrival = -1;
                if (auto* head = getPlayHead()) if (auto position = head->getPosition())
                    if (auto seconds = position->getTimeInSeconds()) arrival = *seconds;
                const char* phases[]{"begin", "value", "hold", "end"};
                File(gestureDeliveryTrace).appendText(JSON::toString(object({
                    {"phase", phases[(int)event.type]}, {"value", event.value},
                    {"sourceSeconds", event.seconds}, {"arrivalSeconds", arrival}}), true) + "\n");
            }
            if (event.type == ParameterEventType::begin && !touching) {
                touching = true;
                p->beginChangeGesture();
            }
            p->sendValueChangedMessageToListeners(event.value);
            if (event.type == ParameterEventType::end && touching) {
                touching = false;
                p->endChangeGesture();
            }
        }
        for (const auto& notice : notices) notice.parameter->sendValueChangedMessageToListeners(notice.value);
        if (displayDirty.exchange(false)) updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    }
    void flushNativeEdits() {
        bool pending = false;
        {
            ReadGuard guard(*this);
            auto* g = guard ? active.load(std::memory_order_acquire) : nullptr;
            pending = g && !g->fault.load()
                && (read(g->mapping.s->parameterEventWrite) != read(g->mapping.s->parameterEventRead)
                    || std::any_of(guiGestureActive.begin(), guiGestureActive.begin() + getParameters().size(),
                                   [](bool touching) { return touching; }));
        }
        if (!pending) return;
        // Complete preceding child UI callbacks before committing the pass.
        String error;
        sync([this] {
            if (auto* g = active.load(); g && !g->fault.load())
                control(*g, Command::flushParameters, {}, 500);
        }, error);
        if (error.isNotEmpty()) { lastError = error; changed(); }
        const ScopedValueSetter<bool> flushScope(flushingGestures, true);
        cancelPendingUpdate();
        handleAsyncUpdate();
    }
    std::array<bool, maxParameters> guiGestureActive{};
    std::array<float, maxParameters> guiGestureValue{};
    uint64_t guiGeneration = 0;
    int64_t guiEventDrops = 0;
    // Opt-in diagnostic used to verify that edit timestamps survive delayed IPC
    // dispatch. It postpones queue draining without blocking either audio thread.
    const int gestureDispatchDelayMs = jlimit(0, 250,
        SystemStats::getEnvironmentVariable("AFM_GESTURE_DISPATCH_DELAY_MS", "0").getIntValue());
    const String gestureDeliveryTrace = SystemStats::getEnvironmentVariable("AFM_GESTURE_DELIVERY_TRACE", "");
    double nextGestureDispatch = 0;
    bool flushingGestures = false;
    const String getName() const override { return description.name; }
    void fillInPluginDescription(PluginDescription& d) const override { d = description; }
    bool acceptsMidi() const override { return midiIn; }
    bool producesMidi() const override { return midiOut; }
    double getTailLengthSeconds() const override { return tail; }
    int getNumPrograms() override { return jmax(1, programs.size()); }
    int getCurrentProgram() override { return program.load(); }
    void setCurrentProgram(int n) override { program = n; async([this, n] { { Barrier lock(*this); if (auto* g = active.load(); g && !g->fault.load()) { MemoryOutputStream s; s.writeInt(n); control(*g, Command::program, s.getMemoryBlock()); } } capture(); }); }
    const String getProgramName(int n) override { return programs[n]; }
    void changeProgramName(int, const String&) override {}
    bool hasEditor() const override { return false; } // host opens child editor through openEditor()
    AudioProcessorEditor* createEditor() override { return nullptr; }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override { return layout.getMainOutputChannelSet() == AudioChannelSet::stereo() && (description.isInstrument ? layout.getMainInputChannelSet().isDisabled() : layout.getMainInputChannelSet() == AudioChannelSet::stereo()); }
    void prepareToPlay(double r, int b) override {
        if (b > maxFrames || b < 1) throw std::runtime_error("Remote block size exceeds 32768 samples");
        if (rate == r && block == b) return;
        String error; sync([this, r, b] { Barrier lock(*this); rate = r; block = b; if (auto* g = active.load(); g && !g->fault.load()) { g->mapping.s->sampleRate = r; g->mapping.s->blockSize = b; control(*g, Command::prepare); } }, error);
    }
    void releaseResources() override {}
    void getStateInformation(MemoryBlock& output) override { output = exportedRecovery(recovery)->state; }
    void setStateInformation(const void* data, int size) override {
        MemoryBlock bytes(data, (size_t)jmax(0, size)); String error;
        sync([this, bytes = std::move(bytes)] {
            Barrier lock(*this); auto* g = active.load(); if (!g || g->fault.load()) throw std::runtime_error("Cannot restore unavailable remote plugin");
            Recovery restore; restore.state = bytes; // Negative count means native state only.
            MemoryOutputStream payload; payload.writeInt(-1); payload.writeInt64((int64)bytes.getSize()); payload.write(bytes.getData(), bytes.getSize());
            try { control(*g, Command::restore, payload.getMemoryBlock(), 60000); }
            catch (...) { markFault(*g, 3); throw; }
            auto next = decodeSnapshot(control(*g, Command::snapshot));
            next.state = bytes; acceptRecovery(std::move(next), true);
            changed();
        }, error);
        if (error.isNotEmpty()) { lastError = error; changed(); }
    }
    void processBlock(AudioBuffer<float>& audio, MidiBuffer& midi) override {
        auto fallback = [&] { if (description.isInstrument) { audio.clear(); midi.clear(); } };
        if (!entered()) { fallback(); return; }
        struct Exit { std::atomic<uint32_t>& b; ~Exit() { b.fetch_sub(2, std::memory_order_release); } } exit{barrier};
        auto* g = active.load(std::memory_order_acquire);
        if (!g || g->reaped || g->fault.load() || audio.getNumSamples() > maxFrames || audio.getNumChannels() < 2) { fallback(); return; }
        if (g->audioOwned.test_and_set(std::memory_order_acquire)) { concurrentCalls.fetch_add(1, std::memory_order_relaxed); fallback(); return; }
        struct AudioExit { std::atomic_flag& flag; ~AudioExit() { flag.clear(std::memory_order_release); } } audioExit{g->audioOwned};
        const auto now = ticks();
        // Explicit offline processing (or a host that has never entered a live
        // callback) has no live deadline. An expired live graph budget stays
        // expired for every subsequent proxy, however late it gets here.
        auto end = deadline.load(std::memory_order_acquire);
        const bool offline = isNonRealtime() || end == 0;
        if (offline) end = now + fromUs(30000000);
        if (end <= now) { fallback(); return; }
        lastEntryBudgetTicks.store(end - now, std::memory_order_relaxed);
        auto& s = *g->mapping.s;
        s.frames = (uint32_t)audio.getNumSamples(); s.nonRealtime = offline;
        for (int c = 0; c < 2; ++c) std::memcpy(s.audio[c], audio.getReadPointer(c), s.frames * sizeof(float));
        s.midiSize = 0;
        for (const auto metadata : midi) {
            auto bytes = metadata.numBytes;
            if (s.midiSize + sizeof(MidiEvent) + bytes > midiBytes) break;
            MidiEvent event{metadata.samplePosition, (uint32_t)bytes};
            std::memcpy(s.midi + s.midiSize, &event, sizeof(event)); s.midiSize += sizeof(event);
            std::memcpy(s.midi + s.midiSize, metadata.data, bytes); s.midiSize += bytes;
        }
        s.position = {};
        if (auto* play = getPlayHead()) if (auto pos = play->getPosition()) {
            auto& p = s.position;
            if (auto v = pos->getTimeInSamples()) { p.samples = *v; p.valid |= 1; }
            if (auto v = pos->getTimeInSeconds()) { p.seconds = *v; p.valid |= 2; }
            if (auto v = pos->getBpm()) { p.bpm = *v; p.valid |= 4; }
            if (auto v = pos->getPpqPosition()) { p.ppq = *v; p.valid |= 8; }
            if (auto v = pos->getTimeSignature()) { p.numerator = v->numerator; p.denominator = v->denominator; p.valid |= 16; }
            if (auto v = pos->getPpqPositionOfLastBarStart()) { p.barStart = *v; p.valid |= 32; }
            if (auto v = pos->getLoopPoints()) { p.loopStart = v->ppqStart; p.loopEnd = v->ppqEnd; p.valid |= 64; }
            p.playing = pos->getIsPlaying(); p.recording = pos->getIsRecording(); p.looping = pos->getIsLooping();
        }
        recording.store(s.position.recording != 0, std::memory_order_relaxed);
        publishParameters(*g);
        const auto seq = ++g->sequence;
        const auto submitted = ticks();
        lastBudgetTicks.store(end - submitted, std::memory_order_relaxed);
        lastRequest.store(seq, std::memory_order_relaxed);
        InterlockedExchange64(&s.request, seq); SetEvent(g->mapping.request);
        const auto spinEnd = std::min(end, ticks() + fromUs(5));
        while (read(s.complete) != seq && ticks() < spinEnd) _mm_pause();
        bool ok = false;
        while (ticks() < end) {
            if (read(s.complete) == seq) { ok = true; break; }
            auto left = end - ticks();
            if (left <= fromUs(150)) { _mm_pause(); continue; }
            LARGE_INTEGER due; due.QuadPart = -std::max<int64_t>(1, (int64_t)(micros(left - fromUs(150)) * 10));
            if (!SetWaitableTimer(g->timer, &due, 0, nullptr, nullptr, FALSE)) break;
            HANDLE handles[]{g->mapping.done.h, g->child->process.h, g->timer.h};
            auto result = WaitForMultipleObjects(3, handles, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0 + 1) { markFault(*g, 1); break; }
            if (result == WAIT_FAILED) break;
        }
        lastWaitTicks.store(ticks() - submitted, std::memory_order_relaxed);
        lastEntered.store(read(s.entered), std::memory_order_relaxed);
        lastComplete.store(read(s.complete), std::memory_order_relaxed);
        const auto childStart = read(s.audioStartTick), childFinish = read(s.audioCompleteTick);
        lastChildTicks.store(childFinish >= childStart ? childFinish - childStart : 0, std::memory_order_relaxed);
        lastChildStage.store(read32(s.audioStage), std::memory_order_relaxed);
        if (!ok) { markFault(*g, WaitForSingleObject(g->child->process, 0) == WAIT_OBJECT_0 ? 1 : 2); fallback(); return; }
        for (int c = 0; c < 2; ++c) std::memcpy(audio.getWritePointer(c), s.audio[c], s.frames * sizeof(float));
        // Phase 1 requires MIDI input. MIDI output remains the caller's existing
        // buffer, avoiding reallocations in the parent's realtime callback.
    }
    String text(int index, float valueIn, const String* parse = nullptr) {
        // Native formatting/conversion is message/control work, never audio IPC.
        String result; String error;
        if (state != 0) return parse ? String(parse->getFloatValue()) : String(valueIn);
        sync([this, index, valueIn, parse, &result] {
            auto* g = active.load(); if (!g || g->fault.load()) return;
            MemoryOutputStream request; request.writeInt(index); request.writeFloat(valueIn); request.writeBool(parse != nullptr); request.writeString(parse ? *parse : String());
            auto response = control(*g, Command::text, request.getMemoryBlock());
            result = String::fromUTF8((const char*)response.getData(), (int)response.getSize());
        }, error);
        return result;
    }
};

RemoteParameter::RemoteParameter(Proxy& p, int i, const var& d) : proxy(p), index(i) {
    id = d["id"].toString(); name = d["name"].toString(); label = d["label"].toString();
    defaultValue = (float)(double)d["default"]; coherent = (float)(double)d["value"]; current = parameterState(coherent.load(), 0);
    steps = (int)d["steps"]; category = (int)d["category"]; discrete = (bool)d["discrete"]; boolean = (bool)d["boolean"];
    automatable = (bool)d["automatable"]; inverted = (bool)d["inverted"]; meta = (bool)d["meta"];
    if (auto* a = d["strings"].getArray()) for (const auto& v : *a) valueStrings.add(v.toString());
}
float RemoteParameter::getValue() const {
    if (delivering == this) return deliveredValue;
    return proxy.state.load() == 0 ? parameterValue(current.load()) : coherent.load();
}
bool RemoteParameter::setHostValue(float v) {
    auto previous = current.load(std::memory_order_acquire);
    while (parameterValue(previous) != v) {
        if (current.compare_exchange_weak(previous, parameterState(v, parameterRevision(previous) + 1))) return true;
    }
    return false;
}
void RemoteParameter::setValue(float v) { if (proxy.state.load() == 0) setHostValue(jlimit(0.0f, 1.0f, v)); }
String RemoteParameter::getText(float v, int max) const { return proxy.text(index, v).substring(0, max); }
float RemoteParameter::getValueForText(const String& t) const { return jlimit(0.0f, 1.0f, proxy.text(index, 0, &t).getFloatValue()); }
}

void configure(const File& root) { runtimeRoot = root.getChildFile("plugin-hosts"); runtimeRoot.createDirectory(); }
void beginBlock(double sampleRate, int frames) { deadline.store(ticks() + fromUs(0.5e6 * frames / jmax(1.0, sampleRate)), std::memory_order_release); }
void setRecording(bool recording) { recordingActive.store(recording, std::memory_order_release); }
std::unique_ptr<AudioPluginInstance> create(const PluginDescription& d, double rate, int block, String& error) {
    if (d.pluginFormatName == "VST" && pluginBinaryBits(File(d.fileOrIdentifier)) != 64) {
        error = "Only 64-bit VST2 plugins are supported"; return {};
    }
    if (d.pluginFormatName != "VST3" && d.pluginFormatName != "VST") { error = "Per-instance isolation supports VST2 and VST3 only"; return {}; }
    // Scanned totals include disabled auxiliary/sidechain buses (e.g. Pro-Q and
    // Kontakt). The child selects and validates the active main stereo layout.
    if (block > maxFrames || block < 1) { error = "Per-instance isolation supports blocks of 1 to 32768 samples"; return {}; }
    try {
        auto p = std::make_unique<Proxy>(d, rate, block);
        if (!p->sync([&] { p->initialise(); }, error)) return {};
        p->setPlayConfigDetails(d.isInstrument ? 0 : 2, 2, rate, block);
        p->setLatencySamples(p->reportedLatency.load());
        return p;
    } catch (const std::exception& e) { error = e.what(); return {}; }
}
bool isRemote(AudioPluginInstance* p) { return dynamic_cast<Proxy*>(p) != nullptr; }
std::vector<float> cachedParameterValues(AudioPluginInstance& instance) {
    if (auto* p = dynamic_cast<Proxy*>(&instance)) return exportedRecovery(p->recovery)->parameters;
    return {};
}
std::shared_ptr<void> pinRecoveryExport(AudioPluginInstance& instance) {
    auto* p = dynamic_cast<Proxy*>(&instance); if (!p) return {};
    auto pin = std::make_shared<ExportPin>();
    pin->store = p->recovery; pin->point = latestRecovery(pin->store); pin->registry = exportRegistry();
    { std::lock_guard lock(pin->registry->mutex); pin->registry->entries[pin->store->identity].emplace_back(pin->identity, pin); }
    return pin;
}
var status(AudioPluginInstance& instance) {
    auto* p = dynamic_cast<Proxy*>(&instance); if (!p) return {};
    String checkpointError;
    { std::lock_guard lock(p->recovery->mutex); checkpointError = p->recovery->checkpointError; }
    Proxy::ReadGuard guard(*p);
    auto* g = guard ? p->active.load(std::memory_order_acquire) : nullptr;
    DWORD exitCode = p->recoveryFailed.load() ? p->recoveryExitCode.load() : p->cachedExitCode.load(); if (g && !p->recoveryFailed.load()) GetExitCodeProcess(g->child->process, &exitCode);
    const auto fault = g ? g->fault.load() : p->cachedFault.load();
    const char* states[]{"running", "crashed", "unresponsive", "loading"};
    Array<var> nativeValues;
    if (g) for (int i = 0; i < jmin(diagnosticParameters, p->getParameters().size()); ++i)
        nativeValues.add(object({{"id", p->getHostedParameter(i)->getParameterID()}, {"name", p->getParameters()[i]->getName(1024)}, {"current", p->getParameters()[i]->getValue()},
            {"host", parameterValue(read(g->mapping.s->parameters[i].hostState))}, {"child", parameterValue(read(g->mapping.s->parameters[i].childState))}, {"observed", value(g->mapping.s->observedParameters[i])}}));
    return object({{"mode", "per_instance"}, {"status", states[jlimit(0, 3, p->state.load())]}, {"name", p->description.name}, {"version", p->description.version},
        {"generation", (int64)p->generationNumber.load()}, {"crashCount", p->crashes.load()}, {"pid", (int64)p->cachedPid.load()},
        {"latencySamples", p->reportedLatency.load()}, {"editorOpen", p->editorState.load() != 0}, {"mmcssError", p->cachedMmcssError.load()},
        {"nativeInputChannels", g ? (int)g->mapping.s->nativeInputChannels : 0}, {"nativeOutputChannels", g ? (int)g->mapping.s->nativeOutputChannels : 0},
        {"checkpointError", checkpointError},
        {"terminationPending", p->terminationPending.load()}, {"terminationError", (int64)p->terminationError.load()}, {"terminationPid", (int64)p->terminationPid.load()}, {"terminationWait", (int64)p->terminationWait.load()},
        {"lastFault", object({{"pid", (int64)p->lastFaultPid.load()}, {"generation", (int64)p->lastFaultGeneration.load()}, {"exitCode", (int64)p->lastFaultExitCode.load()},
            {"reason", p->lastFaultReason.load() == 1 ? "process_exited" : p->lastFaultReason.load() == 2 ? "deadline_exceeded" : p->lastFaultReason.load() == 3 ? "native_state_rejected" : ""}})},
        {"audioDiagnostics", object({{"request", (int64)p->lastRequest.load()}, {"entered", (int64)p->lastEntered.load()}, {"complete", (int64)p->lastComplete.load()},
            {"parameterEventsDropped", g ? (int64)read(g->mapping.s->parameterEventsDropped) : 0},
            {"parameterEventDispatchDelayMs", p->gestureDispatchDelayMs},
            {"entryBudgetUs", micros(p->lastEntryBudgetTicks.load())}, {"submissionBudgetUs", micros(p->lastBudgetTicks.load())}, {"waitUs", micros(p->lastWaitTicks.load())},
            {"childProcessUs", micros(p->lastChildTicks.load())}, {"concurrentCalls", (int64)p->concurrentCalls.load()}, {"stageAtDeadline", p->lastChildStage.load()},
            {"childStage", g ? (int)read32(g->mapping.s->audioStage) : 0}, {"nativeValues", nativeValues},
            {"currentEntered", g ? (int64)read(g->mapping.s->entered) : 0}, {"currentComplete", g ? (int64)read(g->mapping.s->complete) : 0},
            {"currentChildProcessUs", g && read(g->mapping.s->audioCompleteTick) >= read(g->mapping.s->audioStartTick) ? micros(read(g->mapping.s->audioCompleteTick) - read(g->mapping.s->audioStartTick)) : 0.0},
            {"nativeError", g && read32(g->mapping.s->audioErrorReady) ? String::fromUTF8(g->mapping.s->audioError) : String()}})},
        {"exitCode", (int64)exitCode}, {"reason", p->recoveryFailed.load() ? "recovery_failed" : fault ? (fault == 1 ? "process_exited" : fault == 3 ? "native_state_rejected" : "deadline_exceeded") : ""}, {"automaticReload", false}});
}
bool reload(AudioPluginInstance& p, String& error) { if (auto* remote = dynamic_cast<Proxy*>(&p)) return remote->restart(error); error = "Plugin is not isolated"; return false; }
void openEditor(AudioPluginInstance& p, uintptr_t owner) {
    if (auto* remote = dynamic_cast<Proxy*>(&p)) remote->async([remote, owner] {
        // Legacy editors can hold the plugin's DSP lock while constructing UI.
        // Exclude this instance from audio requests until that control call ends.
        // The VST3 path keeps its existing behavior.
        std::optional<Proxy::Barrier> editorBarrier;
        if (remote->description.pluginFormatName == "VST") editorBarrier.emplace(*remote);
        if (auto* g = remote->active.load(); g && !g->fault.load()) {
            g->mapping.s->owner = owner; remote->control(*g, Command::editorOpen); remote->changed();
        }
    });
}
void closeEditor(AudioPluginInstance& p) {
    if (auto* remote = dynamic_cast<Proxy*>(&p)) remote->async([remote] {
        {
            std::optional<Proxy::Barrier> editorBarrier;
            if (remote->description.pluginFormatName == "VST") editorBarrier.emplace(*remote);
            if (auto* g = remote->active.load(); g && !g->fault.load()) remote->control(*g, Command::editorClose);
        }
        if (!remote->recording.load() && !recordingActive.load()) remote->capture();
        remote->changed();
    });
}
void refreshStateCache(AudioPluginInstance& p) { if (auto* remote = dynamic_cast<Proxy*>(&p); remote && !recordingActive.load()) { String error; remote->sync([remote] { if (!recordingActive.load()) remote->capture(); }, error); } }
void flushParameterEvents(AudioPluginInstance& instance) {
    if (auto* remote = dynamic_cast<Proxy*>(&instance)) remote->flushNativeEdits();
}

namespace {
class ChildPlayHead final : public AudioPlayHead {
public:
    Position data;
    std::atomic<int64_t> gestureSamples{-1};
    void setPosition(const Position& next) {
        data = next;
        gestureSamples.store((next.valid & 1) && next.playing ? next.samples : -1, std::memory_order_release);
    }
    Optional<PositionInfo> getPosition() const override {
        PositionInfo p;
        if (data.valid & 1) p.setTimeInSamples(data.samples);
        if (data.valid & 2) p.setTimeInSeconds(data.seconds);
        if (data.valid & 4) p.setBpm(data.bpm);
        if (data.valid & 8) p.setPpqPosition(data.ppq);
        if (data.valid & 16) p.setTimeSignature(TimeSignature{data.numerator, data.denominator});
        if (data.valid & 32) p.setPpqPositionOfLastBarStart(data.barStart);
        if (data.valid & 64) p.setLoopPoints(LoopPoints{data.loopStart, data.loopEnd});
        p.setIsPlaying(data.playing != 0); p.setIsRecording(data.recording != 0); p.setIsLooping(data.looping != 0);
        return p;
    }
};
class ChildRuntime final : private AudioProcessorListener, private Timer {
public:
    Mapping mapping;
    AudioPluginFormatManager formats;
    std::unique_ptr<AudioPluginInstance> plugin;
    ChildPlayHead playhead;
    MidiBuffer midi;
    AudioBuffer<float> barrierAudio{2, maxFrames};
    AudioBuffer<float> auxiliaryAudio, processView;
    std::vector<float*> channelPointers;
    int nativeChannels = 2;
    bool instrument = false;
    std::atomic<uint64_t> barrierRequest{0}, barrierComplete{0};
    std::thread audio;
    std::atomic<bool> audioDone{false};
    std::vector<uint32_t> hostVersions;
    LONG64 lastControl = 0;
    bool closeRequested = false;
    class Window final : public DocumentWindow {
    public:
        ChildRuntime& host;
        Window(ChildRuntime& h, AudioProcessorEditor* editor) : DocumentWindow(h.plugin->getName() + " (isolated)", Colours::darkgrey, DocumentWindow::closeButton), host(h) {
            setUsingNativeTitleBar(true); setContentOwned(editor, true); setResizable(editor->isResizable(), false); centreWithSize(getWidth(), getHeight());
            addToDesktop();
            if (auto* peer = getPeer()) SetWindowLongPtrW((HWND)peer->getNativeHandle(), GWLP_HWNDPARENT, (LONG_PTR)h.mapping.s->owner);
            setVisible(true); toFront(true);
        }
        void closeButtonPressed() override { setVisible(false); host.closeRequested = true; InterlockedExchange(&host.mapping.s->editorOpen, 0); }
    };
    std::unique_ptr<Window> window;
    ChildRuntime(const XmlElement& config) : mapping(config.getStringAttribute("mapping").toWideCharPointer(), false) {
        childCrashDiagnostics = mapping.s;
        PluginDescription description;
        auto* descriptionXml = config.getChildByName("PLUGIN");
        if (!descriptionXml || !description.loadFromXml(*descriptionXml)) throw std::runtime_error("Invalid remote plugin description");
        formats.addFormat(std::make_unique<VST3PluginFormat>());
        formats.addFormat(std::make_unique<VSTPluginFormat>());
        String error;
        plugin = formats.createPluginInstance(description, mapping.s->sampleRate, mapping.s->blockSize, error);
        if (!plugin) throw std::runtime_error(error.toStdString());
        instrument = description.isInstrument;
        // Match Tracktion's native instrument setup. Auxiliary output buses
        // remain child-local scratch channels; only main stereo crosses IPC.
        if (instrument) plugin->enableAllBuses();
        const auto originalLayout = plugin->getBusesLayout();
        mapping.s->originalInputChannels = (uint32_t)plugin->getTotalNumInputChannels();
        mapping.s->originalOutputChannels = (uint32_t)plugin->getTotalNumOutputChannels();
        AudioProcessor::BusesLayout layout;
        for (int i = 0; i < plugin->getBusCount(true); ++i) layout.inputBuses.add(i == 0 && !description.isInstrument ? AudioChannelSet::stereo() : AudioChannelSet::disabled());
        for (int i = 0; i < plugin->getBusCount(false); ++i) {
            auto channels = i == 0 ? AudioChannelSet::stereo() : AudioChannelSet::disabled();
            if (instrument && i > 0) channels = originalLayout.outputBuses[i];
            layout.outputBuses.add(channels);
        }
        if (!plugin->setBusesLayout(layout)) {
            // Some instruments (notably fixed multi-output variants) refuse to
            // deactivate their auxiliary buses. Retain those native buses in
            // child-only scratch storage; only the main stereo pair crosses IPC.
            plugin->setBusesLayout(originalLayout);
            auto retained = originalLayout;
            if (!retained.outputBuses.isEmpty()) retained.outputBuses.set(0, AudioChannelSet::stereo());
            if (!instrument && !retained.inputBuses.isEmpty()) retained.inputBuses.set(0, AudioChannelSet::stereo());
            plugin->setBusesLayout(retained);
        }
        const auto actualLayout = plugin->getBusesLayout();
        if (actualLayout.getMainOutputChannelSet() != AudioChannelSet::stereo()
            || (!instrument && actualLayout.getMainInputChannelSet() != AudioChannelSet::stereo()))
            throw std::runtime_error(("Plugin cannot expose a stereo main bus: input=" + actualLayout.getMainInputChannelSet().getDescription()
                + ", output=" + actualLayout.getMainOutputChannelSet().getDescription()).toStdString());
        nativeChannels = jmax(2, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels());
        if (nativeChannels > 256) throw std::runtime_error("Plugin native bus layout exceeds 256 child scratch channels");
        mapping.s->nativeInputChannels = (uint32_t)plugin->getTotalNumInputChannels();
        mapping.s->nativeOutputChannels = (uint32_t)plugin->getTotalNumOutputChannels();
        if (nativeChannels > 2) auxiliaryAudio.setSize(nativeChannels - 2, maxFrames);
        channelPointers.resize((size_t)nativeChannels);
        channelPointers[0] = barrierAudio.getWritePointer(0); channelPointers[1] = barrierAudio.getWritePointer(1);
        for (int i = 2; i < nativeChannels; ++i) channelPointers[i] = auxiliaryAudio.getWritePointer(i - 2);
        // Allocate even a >32-channel JUCE pointer table here, never on audio.
        processView.setDataToReferTo(channelPointers.data(), nativeChannels, maxFrames);
        if (plugin->getParameters().size() > maxParameters) throw std::runtime_error("Plugin exposes more than 32768 parameters");
        for (auto* p : plugin->getParameters()) if (dynamic_cast<HostedAudioProcessorParameter*>(p) == nullptr) throw std::runtime_error("Plugin parameter has no stable native hosted ID");
        mapping.s->parameterCount = (uint32_t)plugin->getParameters().size();
        hostVersions.resize(plugin->getParameters().size());
        plugin->setPlayHead(&playhead); plugin->setRateAndBufferSizeDetails(mapping.s->sampleRate, mapping.s->blockSize);
        plugin->prepareToPlay(mapping.s->sampleRate, mapping.s->blockSize);
        midi.ensureSize(midiBytes);
        plugin->addListener(this); publishAll();
        InterlockedExchange(&mapping.s->latency, plugin->getLatencySamples());
        audio = std::thread([this] { audioLoop(); });
        while (read32(mapping.s->mmcssError) == -1) Sleep(1);
        InterlockedExchange(&mapping.s->ready, 1);
        startTimer(10);
    }
    ~ChildRuntime() override {
        stopTimer();
        InterlockedExchange(&mapping.s->stop, 1); SetEvent(mapping.request);
        while (!audioDone.load()) MessageManager::getInstance()->runDispatchLoopUntil(2);
        if (audio.joinable()) audio.join();
        window.reset();
        if (plugin) { plugin->removeListener(this); plugin->releaseResources(); plugin->setPlayHead(nullptr); }
        childCrashDiagnostics = nullptr;
    }
    void audioProcessorParameterChanged(AudioProcessor*, int index, float v) override {
        if (index < 0 || index >= (int)mapping.s->parameterCount) return;
        auto& p = mapping.s->parameters[index];
        InterlockedExchange64(&p.childState, (LONG64)parameterState(v, (uint32_t)read32(p.appliedHostVersion)));
        InterlockedIncrement(&p.childVersion);
        if (read32(p.gesture)) publishParameterEvent(index, ParameterEventType::value, v);
    }
    void audioProcessorParameterChangeGestureBegin(AudioProcessor*, int index) override { gesture(index, true); }
    void audioProcessorParameterChangeGestureEnd(AudioProcessor*, int index) override { gesture(index, false); }
    void gesture(int index, bool begin) {
        if (index < 0 || index >= (int)mapping.s->parameterCount) return;
        auto& p = mapping.s->parameters[index];
        if (!begin) InterlockedExchange(&p.gesture, 0);
        publishParameterEvent(index, begin ? ParameterEventType::begin : ParameterEventType::end,
                              plugin->getParameters()[index]->getValue());
        if (begin) InterlockedExchange(&p.gesture, 1);
    }
    void publishParameterEvent(int index, ParameterEventType type, float value) {
        const auto samples = playhead.gestureSamples.load(std::memory_order_acquire);
        auto& pending = mapping.s->parameters[index].eventsPending;
        InterlockedIncrement(&pending);
        if (!pushParameterEvent(*mapping.s, {(uint32_t)index, type, value,
            samples >= 0 ? samples / mapping.s->sampleRate : -1})) InterlockedDecrement(&pending);
    }
    void publishGestureHolds() {
        for (int i = 0; i < (int)mapping.s->parameterCount; ++i) {
            auto& parameter = mapping.s->parameters[i];
            if (read32(parameter.gesture))
                publishParameterEvent(i, ParameterEventType::hold, parameterValue(read(parameter.childState)));
        }
    }
    void timerCallback() override { publishGestureHolds(); }
    void audioProcessorChanged(AudioProcessor*, const AudioProcessorListener::ChangeDetails&) override { InterlockedExchange(&mapping.s->latency, plugin->getLatencySamples()); }
    void publishAll() {
        for (int i = 0; i < plugin->getParameters().size(); ++i) audioProcessorParameterChanged(plugin.get(), i, plugin->getParameters()[i]->getValue());
    }
    void applyParameters() {
        for (int i = 0; i < plugin->getParameters().size(); ++i) {
            auto& p = mapping.s->parameters[i]; const auto state = (uint64_t)read(p.hostState);
            const auto revision = parameterRevision(state);
            if (revision != hostVersions[i]) {
                hostVersions[i] = revision;
                InterlockedExchange(&p.appliedHostVersion, (LONG)revision);
                plugin->getParameters()[i]->setValue(parameterValue(state));
                // Host writes are acknowledgements, not plugin-origin edits.
                // Only real listener callbacks advance childVersion.
                InterlockedExchange64(&p.childState, (LONG64)parameterState(plugin->getParameters()[i]->getValue(), revision));
            }
        }
    }
    AudioBuffer<float>& audioView(float* left, float* right, int frames) {
        channelPointers[0] = left; channelPointers[1] = right;
        for (int i = 2; i < nativeChannels; ++i) auxiliaryAudio.clear(i - 2, 0, frames);
        processView.setDataToReferTo(channelPointers.data(), nativeChannels, frames);
        if (instrument && mapping.s->nativeInputChannels > 0) { processView.clear(0, 0, frames); processView.clear(1, 0, frames); }
        return processView;
    }
    void audioLoop() {
        Mmcss registration; InterlockedExchange(&mapping.s->mmcssError, registration.error);
        LONG64 last = 0;
        try {
            while (!read32(mapping.s->stop)) {
                const auto requestedBarrier = barrierRequest.load(std::memory_order_acquire);
                if (requestedBarrier != barrierComplete.load(std::memory_order_relaxed)) {
                    InterlockedExchange(&mapping.s->audioStage, 1);
                    applyParameters();
                    barrierAudio.clear(); midi.clear();
                    auto saved = playhead.data;
                    playhead.setPosition(mapping.s->position);
                    // The first checkpoint precedes any graph callback. VST3
                    // requires a valid sample position even for a silent flush.
                    if (playhead.data.valid == 0) playhead.data.valid = 1 | 2 | 4 | 8 | 16 | 32;
                    playhead.data.playing = playhead.data.recording = 0;
                    const auto frames = jlimit(1, maxFrames, mapping.s->blockSize);
                    auto& buffer = audioView(barrierAudio.getWritePointer(0), barrierAudio.getWritePointer(1), frames);
                    InterlockedExchange(&mapping.s->audioStage, 2);
                    plugin->processBlock(buffer, midi);
                    InterlockedExchange(&mapping.s->audioStage, 3);
                    playhead.setPosition(saved);
                    InterlockedExchange(&mapping.s->latency, plugin->getLatencySamples());
                    barrierComplete.store(requestedBarrier, std::memory_order_release);
                    SetEvent(mapping.done);
                    continue;
                }
                auto spinEnd = ticks() + fromUs(5);
                while (read(mapping.s->request) == last && ticks() < spinEnd) _mm_pause();
                if (read(mapping.s->request) == last) { WaitForSingleObject(mapping.request, 100); continue; }
                auto seq = read(mapping.s->request); auto& s = *mapping.s;
                if (s.frames > maxFrames) break;
                InterlockedExchange64(&s.audioStartTick, ticks());
                InterlockedExchange64(&s.entered, seq);
                InterlockedExchange(&s.audioStage, 10);
                applyParameters();
                for (int i = 0; i < jmin(diagnosticParameters, plugin->getParameters().size()); ++i) value(s.observedParameters[i], plugin->getParameters()[i]->getValue());
                InterlockedExchange(&s.audioStage, 20);
                playhead.setPosition(s.position);
                InterlockedExchange(&s.audioStage, 30);
                plugin->setNonRealtime(s.nonRealtime != 0);
                InterlockedExchange(&s.audioStage, 40);
                auto& buffer = audioView(s.audio[0], s.audio[1], (int)s.frames);
                midi.clear();
                InterlockedExchange(&s.audioStage, 50);
                uint32_t offset = 0;
                while (offset + sizeof(MidiEvent) <= s.midiSize) {
                    MidiEvent e; std::memcpy(&e, s.midi + offset, sizeof(e)); offset += sizeof(e);
                    if (offset + e.bytes > s.midiSize || e.bytes > midiBytes) break;
                    midi.addEvent(s.midi + offset, (int)e.bytes, e.offset); offset += e.bytes;
                }
                InterlockedExchange(&s.audioStage, 60);
                plugin->processBlock(buffer, midi);
                InterlockedExchange(&s.audioStage, 70);
                InterlockedExchange(&s.latency, plugin->getLatencySamples());
                InterlockedExchange(&s.audioStage, 80);
                InterlockedExchange64(&s.audioCompleteTick, ticks());
                InterlockedExchange64(&s.complete, seq); last = seq; SetEvent(mapping.done);
                InterlockedExchange(&s.audioStage, 90);
            }
        } catch (const std::exception& e) {
            const auto bytes = std::min(std::strlen(e.what()), sizeof(mapping.s->audioError) - 1);
            std::memcpy(mapping.s->audioError, e.what(), bytes); mapping.s->audioError[bytes] = 0;
            InterlockedExchange(&mapping.s->audioErrorReady, 1); InterlockedExchange(&mapping.s->audioStage, 100); InterlockedExchange(&mapping.s->stop, 1);
        } catch (...) {
            constexpr char error[] = "Unknown native audio exception";
            std::memcpy(mapping.s->audioError, error, sizeof(error));
            InterlockedExchange(&mapping.s->audioErrorReady, 1); InterlockedExchange(&mapping.s->audioStage, 101); InterlockedExchange(&mapping.s->stop, 1);
        }
        audioDone = true;
    }
    MemoryBlock metadata() {
        Array<var> parameters, names;
        for (auto* p : plugin->getParameters()) {
            InterlockedExchange(&mapping.s->controlParameter, p->getParameterIndex());
            InterlockedExchange(&mapping.s->controlStage, 1);
            Array<var> strings; for (const auto& s : p->getAllValueStrings()) strings.add(s);
            InterlockedExchange(&mapping.s->controlStage, 2);
            parameters.add(object({{"id", static_cast<HostedAudioProcessorParameter*>(p)->getParameterID()}, {"name", p->getName(1024)}, {"label", p->getLabel()},
                {"value", p->getValue()}, {"default", p->getDefaultValue()}, {"steps", p->getNumSteps()}, {"category", (int)p->getCategory()},
                {"discrete", p->isDiscrete()}, {"boolean", p->isBoolean()}, {"automatable", p->isAutomatable()}, {"inverted", p->isOrientationInverted()}, {"meta", p->isMetaParameter()}, {"strings", strings}}));
        }
        InterlockedExchange(&mapping.s->controlStage, 3);
        for (int i = 0; i < plugin->getNumPrograms(); ++i) names.add(plugin->getProgramName(i));
        InterlockedExchange(&mapping.s->controlStage, 4);
        auto text = JSON::toString(object({{"parameters", parameters}, {"programs", names}, {"midiIn", plugin->acceptsMidi()}, {"midiOut", plugin->producesMidi()}, {"tail", plugin->getTailLengthSeconds()}}), true);
        return MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
    }
    void processBarrier() {
        // VST3 controllers may defer edits until processBlock transfers them to
        // the component. Excluding in-flight callbacks alone is insufficient.
        // Run the barrier on the sole MMCSS audio worker, using preallocated
        // silence and no MIDI; the parent has already paused this proxy.
        const auto request = barrierRequest.fetch_add(1, std::memory_order_release) + 1;
        SetEvent(mapping.request);
        const auto barrierBudget = jlimit(100000.0, 2000000.0, 2.0e6 * mapping.s->blockSize / jmax(1.0, mapping.s->sampleRate));
        const auto end = ticks() + fromUs(barrierBudget);
        while (barrierComplete.load(std::memory_order_acquire) != request) {
            if (audioDone.load() || ticks() >= end) throw std::runtime_error("Plugin state processing barrier timed out");
            MessageManager::getInstance()->runDispatchLoopUntil(1);
        }
    }
    MemoryBlock snapshot() {
        InterlockedExchange(&mapping.s->controlStage, 11);
        processBarrier();
        InterlockedExchange(&mapping.s->controlStage, 12);
        MemoryBlock state; plugin->getStateInformation(state);
        InterlockedExchange(&mapping.s->controlStage, 13);
        if (state.getSize() > controlBytes - 12 - (size_t)plugin->getParameters().size() * sizeof(float))
            throw std::runtime_error("Plugin state exceeds 64 MiB recovery limit");
        std::vector<float> parameters;
        parameters.reserve((size_t)plugin->getParameters().size());
        for (auto* p : plugin->getParameters()) parameters.push_back(p->getValue());
        // Validation runs in a separate unpublished process. A checkpoint must
        // never call setStateInformation on this live processor.
        MemoryOutputStream output;
        output.writeInt(plugin->getParameters().size()); output.writeInt64((int64)state.getSize());
        for (auto v : parameters) output.writeFloat(v);
        output.write(state.getData(), state.getSize()); publishAll(); return output.getMemoryBlock();
    }
    void restore(const MemoryBlock& bytes) {
        MemoryInputStream input(bytes, false); auto count = input.readInt(); auto size = input.readInt64();
        if ((count != -1 && count != plugin->getParameters().size()) || size < 0 || size > (int64)controlBytes || input.getNumBytesRemaining() != (count < 0 ? 0 : count * 4) + size)
            throw std::runtime_error("Invalid remote state envelope");
        std::vector<float> parameters;
        for (int i = 0; i < count; ++i) parameters.push_back(input.readFloat());
        MemoryBlock state; state.setSize((size_t)size); input.read(state.getData(), (int)size);
        try { plugin->setStateInformation(state.getData(), (int)state.getSize()); }
        catch (const std::bad_alloc&) { throw; } // resource failure, not malformed native state
        catch (const std::exception& e) { throw NativeStateRejected(e.what()); }
        catch (...) { throw NativeStateRejected("Native plugin rejected restore"); }
        for (int i = 0; i < count; ++i)
            if (plugin->getParameters()[i]->getValue() != parameters[i]) plugin->getParameters()[i]->setValue(parameters[i]);
        processBarrier();
        publishAll(); InterlockedExchange(&mapping.s->latency, plugin->getLatencySamples());
    }
    void service() {
        // Native X requests are finalized outside the window callback, without
        // retaining a raw host pointer in an asynchronous JUCE message.
        if (closeRequested) { closeRequested = false; window.reset(); }
        const auto seq = read(mapping.s->controlRequest); if (seq == lastControl) return;
        auto& s = *mapping.s;
        MemoryBlock response;
        try {
            if (s.controlSize > controlBytes) throw std::runtime_error("Oversized remote control request");
            MemoryBlock input(mapping.control, s.controlSize);
            switch ((Command)s.command) {
                case Command::describe: response = metadata(); break;
                case Command::snapshot: response = snapshot(); break;
                case Command::restore: restore(input); break;
                case Command::prepare: plugin->releaseResources(); plugin->setRateAndBufferSizeDetails(s.sampleRate, s.blockSize); plugin->prepareToPlay(s.sampleRate, s.blockSize); break;
                case Command::editorOpen: {
                    if (!window) { auto* editor = plugin->createEditorAndMakeActive(); if (!editor) throw std::runtime_error("Plugin has no native editor"); window = std::make_unique<Window>(*this, editor); }
                    else { if (auto* peer = window->getPeer()) SetWindowLongPtrW((HWND)peer->getNativeHandle(), GWLP_HWNDPARENT, (LONG_PTR)s.owner); window->setVisible(true); window->toFront(true); }
                    InterlockedExchange(&s.editorOpen, 1); break;
                }
                case Command::editorClose: window.reset(); InterlockedExchange(&s.editorOpen, 0); break;
                case Command::program: { MemoryInputStream stream(input, false); plugin->setCurrentProgram(stream.readInt()); break; }
                case Command::flushParameters: publishGestureHolds(); break;
                case Command::text: {
                    MemoryInputStream stream(input, false); auto index = stream.readInt(); auto v = stream.readFloat(); auto parse = stream.readBool(); auto text = stream.readString();
                    if (index < 0 || index >= plugin->getParameters().size()) throw std::runtime_error("Invalid native parameter index");
                    auto* p = plugin->getParameters()[index]; auto result = parse ? String(p->getValueForText(text), 9) : p->getText(v, 1024);
                    response = MemoryBlock(result.toRawUTF8(), result.getNumBytesAsUTF8()); break;
                }
                default: throw std::runtime_error("Unknown remote control command");
            }
            if (response.getSize() > controlBytes) throw std::runtime_error("Plugin state exceeds 64 MiB control limit");
            s.controlError = 0;
        } catch (const NativeStateRejected& e) { String error(e.what()); response = MemoryBlock(error.toRawUTF8(), error.getNumBytesAsUTF8()); s.controlError = 3; }
        catch (const std::exception& e) { String error(e.what()); response = MemoryBlock(error.toRawUTF8(), error.getNumBytesAsUTF8()); s.controlError = error.contains("processing barrier timed out") ? 2 : 1; }
        catch (...) { String error("Native plugin rejected control operation"); response = MemoryBlock(error.toRawUTF8(), error.getNumBytesAsUTF8()); s.controlError = 1; }
        if (response.getSize()) std::memcpy(mapping.control, response.getData(), response.getSize());
        s.responseSize = (uint32_t)response.getSize(); InterlockedExchange64(&s.controlComplete, seq); lastControl = seq; SetEvent(mapping.controlDone);
    }
};
}

int runChild(const StringArray& args) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(childExceptionFilter);
    auto index = args.indexOf("--remote"); if (index < 0 || index + 1 >= args.size()) return 2;
    auto config = XmlDocument::parse(File(args[index + 1])); if (!config) return 2;
    try {
        ChildRuntime runtime(*config);
        while (!read32(runtime.mapping.s->stop)) {
            runtime.service();
            MessageManager::getInstance()->runDispatchLoopUntil(1);
        }
        return 0;
    } catch (const std::exception& e) {
        childCrashDiagnostics = nullptr;
        try {
            Mapping mapping(config->getStringAttribute("mapping").toWideCharPointer(), false);
            auto text = String(e.what()); auto bytes = jmin((size_t)text.getNumBytesAsUTF8(), controlBytes - 1);
            std::memcpy(mapping.control, text.toRawUTF8(), bytes); mapping.control[bytes] = 0; InterlockedExchange(&mapping.s->ready, -1);
            Sleep(100);
        } catch (...) {}
        return 3;
    }
}
}
