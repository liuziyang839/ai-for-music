#include "RemotePluginInstance.h"
#include "RemotePluginRecovery.h"
#include "PluginHostTransport.h"
#include "PluginArchitecture.h"
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <thread>
#include <psapi.h>

namespace afm::remotePlugin {
using namespace juce;
using namespace ipc;
namespace {
File runtimeRoot;
std::atomic<int64_t> deadline{0};
std::atomic<bool> recordingActive{false};
thread_local Shared* childCrashDiagnostics = nullptr;
LONG WINAPI childExceptionFilter(EXCEPTION_POINTERS* exception) noexcept {
    if (auto* diagnostics = childCrashDiagnostics; diagnostics && exception && exception->ExceptionRecord) {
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
using BusLayout = AudioProcessor::BusesLayout;

int totalChannels(const Array<AudioChannelSet>& buses) {
    int channels = 0;
    for (const auto& bus : buses) channels += bus.size();
    return channels;
}
int processingChannels(const BusLayout& layout) {
    return jmax(1, totalChannels(layout.inputBuses), totalChannels(layout.outputBuses));
}
void writeChannelSet(OutputStream& output, const AudioChannelSet& set) {
    const auto types = set.getChannelTypes();
    output.writeInt(types.size());
    for (const auto type : types) output.writeInt((int)type);
}
AudioChannelSet readChannelSet(MemoryInputStream& input) {
    const auto count = input.readInt();
    if (count < 0 || count > maxAudioChannels || input.getNumBytesRemaining() < count * 4)
        throw std::runtime_error("Invalid remote channel set");
    AudioChannelSet result;
    for (int i = 0; i < count; ++i) {
        const auto type = input.readInt();
        if (type < AudioChannelSet::unknown || type >= AudioChannelSet::discreteChannel0 + maxAudioChannels)
            throw std::runtime_error("Invalid remote channel type");
        result.addChannel((AudioChannelSet::ChannelType)type);
    }
    if (result.size() != count) throw std::runtime_error("Duplicate remote channel type");
    return result;
}
void writeLayout(OutputStream& output, const BusLayout& layout) {
    for (const auto* buses : {&layout.inputBuses, &layout.outputBuses}) {
        output.writeInt(buses->size());
        for (const auto& set : *buses) writeChannelSet(output, set);
    }
}
BusLayout readLayout(MemoryInputStream& input, const AudioProcessor& processor) {
    BusLayout result;
    for (const bool isInput : {true, false}) {
        auto& buses = isInput ? result.inputBuses : result.outputBuses;
        const auto count = input.readInt();
        if (count != processor.getBusCount(isInput)) throw std::runtime_error("Invalid remote bus count");
        for (int i = 0; i < count; ++i) buses.add(readChannelSet(input));
    }
    if (!input.isExhausted() || processingChannels(result) > maxAudioChannels)
        throw std::runtime_error("Invalid remote bus layout");
    return result;
}

struct MidiPacket {
    uint32_t bytes = 0, dropped = 0;
};
template <typename Write>
MidiPacket packMidi(const MidiBuffer& midi, Write write, uint32_t capacity = midiBytes) {
    MidiPacket packet;
    for (const auto message : midi) {
        const MidiEvent event{message.samplePosition, (uint32_t)message.numBytes};
        const auto size = sizeof(event) + event.bytes;
        if (size > capacity - packet.bytes) { ++packet.dropped; continue; }
        write(packet.bytes, &event, sizeof(event));
        write(packet.bytes + sizeof(event), message.data, event.bytes);
        packet.bytes += (uint32_t)size;
    }
    return packet;
}
// The caller owns its JUCE MIDI buffer. Never grow it on the audio thread.
uint32_t unpackMidi(MidiBuffer& midi, const uint8_t* data, uint32_t bytes) {
    midi.clear();
    if (bytes > midiBytes) return 0;
    uint32_t dropped = 0;
    for (uint32_t offset = 0; bytes - offset >= sizeof(MidiEvent);) {
        MidiEvent event;
        std::memcpy(&event, data + offset, sizeof(event));
        const auto size = sizeof(event) + event.bytes;
        if (size > bytes - offset || event.bytes == 0) break;
        if (!midi.appendEventWithinCapacity(data + offset + sizeof(event), (int)event.bytes, event.offset))
            ++dropped;
        offset += (uint32_t)size;
    }
    return dropped;
}

std::wstring childExecutable() {
    return File::getSpecialLocation(File::currentExecutableFile).getFullPathName().toWideCharPointer();
}

struct GroupProcess {
    GroupMapping mapping{(String("Local\\AFM-group-") + Uuid().toString()).toWideCharPointer(), true};
    std::shared_ptr<Child> child;
    explicit GroupProcess(bool offline) {
        mapping.mailbox->offline = offline;
        child = std::make_shared<Child>(childExecutable(),
            L"--plugin-host --remote-group \"" + mapping.name + L"\"");
    }
    std::mutex attachment, termination;
    std::atomic<int> fault{0};
    std::atomic<bool> plannedStop{false};
    std::atomic<int64_t> calls{0}, totalTicks{0}, maxTicks{0}, timeouts{0};

    int quarantine(int reason) noexcept {
        int healthy = 0;
        if (fault.compare_exchange_strong(healthy, reason) && reason == 2)
            timeouts.fetch_add(1, std::memory_order_relaxed);
        return fault.load();
    }

    bool stop(DWORD& wait, DWORD& error) {
        std::lock_guard lock(termination);
        wait = WaitForSingleObject(child->process, 0);
        if (wait == WAIT_OBJECT_0) return true;
        if (!TerminateJobObject(child->job, 0xAF01)) {
            error = GetLastError();
            return false;
        }
        wait = WaitForSingleObject(child->process, 5000);
        if (wait == WAIT_OBJECT_0) return true;
        error = wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
        return false;
    }

    void attach(const File& config) {
        std::lock_guard lock(attachment);
        if (fault.load()) throw std::runtime_error("Plugin group is unavailable");
        const std::wstring path = config.getFullPathName().toWideCharPointer();
        auto& box = *mapping.mailbox;
        if (path.size() >= std::size(box.config)) throw std::runtime_error("Remote plugin configuration path is too long");
        std::copy(path.cbegin(), path.cend(), box.config);
        box.config[path.size()] = 0;
        const auto seq = InterlockedIncrement64(&box.request);
        const auto end = ticks() + fromUs(120000000);
        while (read(box.complete) != seq) {
            if (fault.load() || WaitForSingleObject(child->process, 0) == WAIT_OBJECT_0) {
                quarantine(1);
                throw std::runtime_error("Plugin group exited while loading");
            }
            if (ticks() >= end) {
                quarantine(2);
                throw std::runtime_error("Plugin group loading timed out");
            }
            Sleep(1);
        }
    }

    void measure(int64_t elapsed) noexcept {
        calls.fetch_add(1, std::memory_order_relaxed);
        totalTicks.fetch_add(elapsed, std::memory_order_relaxed);
        auto max = maxTicks.load(std::memory_order_relaxed);
        while (elapsed > max && !maxTicks.compare_exchange_weak(max, elapsed, std::memory_order_relaxed)) {}
    }
};

struct ProcessGroup {
    const GroupRoute route;
    const String id = Uuid().toString();
    std::mutex mutex;
    std::shared_ptr<GroupProcess> current;
    std::atomic<bool> reloading{false};

    explicit ProcessGroup(GroupRoute r) : route(std::move(r)) {}

    std::shared_ptr<GroupProcess> process() {
        std::lock_guard lock(mutex);
        if (!current) current = std::make_shared<GroupProcess>(route.offline);
        if (current->fault.load()) throw std::runtime_error("Reload the unavailable plugin group before adding instances");
        return current;
    }

    bool retire(String& error, bool failed = false) {
        std::lock_guard lock(mutex);
        if (!current) return true;
        if (failed) current->quarantine(1);
        else current->plannedStop.store(true, std::memory_order_release);
        DWORD wait = 0, code = 0;
        if (!current->stop(wait, code)) {
            current->plannedStop.store(false, std::memory_order_release);
            current->quarantine(2);
            error = "Could not terminate plugin group: " + String((int64)code);
            return false;
        }
        current.reset();
        return true;
    }
};

std::shared_ptr<ProcessGroup> findGroup(const GroupRoute& route) {
    if (route.grouping.isEmpty() || route.grouping == "instance") return {};
    using Key = std::tuple<String, String, String>;
    static std::mutex mutex;
    static std::map<Key, std::weak_ptr<ProcessGroup>> groups;
    std::lock_guard lock(mutex);
    for (auto entry = groups.begin(); entry != groups.end();) {
        if (entry->second.expired()) entry = groups.erase(entry);
        else ++entry;
    }
    auto& entry = groups[{route.scope, route.grouping, route.key}];
    if (auto group = entry.lock()) return group;
    auto group = std::make_shared<ProcessGroup>(route);
    entry = group;
    return group;
}

struct Generation {
    Mapping mapping;
    std::unique_ptr<AudioMapping> audio;
    uint64_t audioRevision = 0;
    File config;
    std::shared_ptr<GroupProcess> group;
    std::shared_ptr<Child> child;
    Handle timer{CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)};
    LONG64 sequence = 0, controlSequence = 0;
    // Audio-thread only (guarded by audioOwned): a live request that missed its deadline but is still running.
    LONG64 lateSequence = 0;
    int64_t lateSince = 0;
    uint64_t number;
    DWORD pid = 0;
    std::atomic<int> fault{0}; // 1 = process exit, 2 = timeout, 3 = rejected state
    std::atomic<int64_t> calls{0}, totalTicks{0}, maxTicks{0}, timeouts{0};
    std::atomic_flag audioOwned = ATOMIC_FLAG_INIT;
    bool reaped = false; // written by supervisor; active readers protected by barrier
    bool validator = false;
    DWORD terminationError = 0, lastTerminationWait = WAIT_TIMEOUT;
    Generation(const PluginDescription& d, double rate, int block, uint64_t n, std::shared_ptr<GroupProcess> process, bool offline)
        : mapping((String("Local\\AFM-product-") + Uuid().toString()).toWideCharPointer(), true), group(std::move(process)), number(n) {
        auto dir = runtimeRoot.exists() ? runtimeRoot : File::getSpecialLocation(File::tempDirectory).getChildFile("AIForMusic-remote");
        dir.createDirectory();
        config = dir.getChildFile("plugin-" + Uuid().toString() + ".xml");
        XmlElement xml("RemotePlugin");
        xml.setAttribute("mapping", String(mapping.name.c_str())); xml.setAttribute("sampleRate", rate); xml.setAttribute("blockSize", block);
        xml.setAttribute("offline", offline);
        xml.addChildElement(d.createXml().release());
        if (!xml.writeTo(config)) throw std::runtime_error("Cannot write remote plugin configuration");
        mapping.s->sampleRate = rate; mapping.s->blockSize = block;
        try {
            if (group) {
                child = group->child;
                group->attach(config);
            } else {
                child = std::make_shared<Child>(childExecutable(),
                    (String("--plugin-host --remote \"") + config.getFullPathName() + "\"").toWideCharPointer());
            }
        } catch (...) {
            config.deleteFile();
            throw;
        }
        pid = GetProcessId(child->process);
    }
    ~Generation() {
        if (group && !reaped) {
            // An exception before the proxy publishes this candidate can leave
            // a live slot in the shared child. Request child-side destruction.
            InterlockedExchange(&mapping.s->stop, 1);
            SetEvent(group->mapping.audioRequest);
        }
        config.deleteFile();
    }

    int faultReason() const noexcept {
        const auto local = fault.load();
        return local ? local : group ? group->fault.load() : 0;
    }

    void measure(int64_t elapsed) noexcept {
        if (group) { group->measure(elapsed); return; }
        calls.fetch_add(1, std::memory_order_relaxed);
        totalTicks.fetch_add(elapsed, std::memory_order_relaxed);
        auto max = maxTicks.load(std::memory_order_relaxed);
        while (elapsed > max && !maxTicks.compare_exchange_weak(max, elapsed, std::memory_order_relaxed)) {}
    }

    bool tryReap() noexcept {
        if (!child || reaped) return true;
        InterlockedExchange(&mapping.s->stop, 1); SetEvent(mapping.request);
        // Only called by the control/supervisor worker, never processBlock.
        if (group) {
            SetEvent(group->mapping.audioRequest);
            if (group->fault.load() || fault.load()) {
                if (!group->stop(lastTerminationWait, terminationError)) return false;
            } else {
                const auto end = ticks() + fromUs(100000);
                while (!read32(mapping.s->detached) && ticks() < end) {
                    if (WaitForSingleObject(child->process, 1) == WAIT_OBJECT_0) break;
                }
                if (!read32(mapping.s->detached) && WaitForSingleObject(child->process, 0) != WAIT_OBJECT_0) {
                    terminationError = ERROR_TIMEOUT;
                    return false;
                }
            }
            reaped = true;
            terminationError = 0;
            return true;
        }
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
    const GroupRoute groupRoute;
    const std::shared_ptr<ProcessGroup> group;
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
    BusLayout preparedLayout;
    bool preparedOffline = false;
    std::array<std::vector<BusProperties>, 2> initialBuses;
    std::array<uint8_t, midiBytes> midiScratch;
    std::atomic<int64_t> midiOutputDropped{0};
    // Late-block tolerance (audio thread only, except the diagnostic atomics). A live block that misses its deadline
    // plays the fallback while the child finishes; its MIDI was already delivered. MIDI of blocks skipped while the
    // child is still busy is carried (packed, sample 0) into the next submitted block, so notes are not lost.
    std::array<uint8_t, midiBytes> carriedMidi;
    uint32_t carriedMidiBytes = 0;
    double lateDebtSeconds = 0;
    uint64_t lateGeneration = 0;
    std::atomic<int64_t> lateBlocks{0}, carriedMidiEvents{0}, carriedMidiDropped{0};
    std::atomic<int64_t> lateDebtMicros{0};
    bool midiIn = false, midiOut = false, midiEffect = false;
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
    Proxy(const PluginDescription& d, double r, int b, GroupRoute route)
        : AudioPluginInstance(BusesProperties{}), description(d), groupRoute(std::move(route)),
          group(findGroup(groupRoute)), rate(r), block(b) {
        supervisor = std::thread([this] { supervise(); });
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
        if (g.group) {
            if (g.group->plannedStop.load(std::memory_order_acquire) && !g.group->fault.load()) return;
            why = g.group->quarantine(why);
        }
        int expected = 0;
        if (g.fault.compare_exchange_strong(expected, why)) {
            if (!g.group && why == 2) g.timeouts.fetch_add(1, std::memory_order_relaxed);
            if (g.validator) return; // checkpoint helper failure is not a live-source fault
            cachedFault = why; lastFaultPid = g.pid; lastFaultGeneration = g.number; lastFaultReason = why;
            lastFaultExitCode = STILL_ACTIVE;
            state.store(why == 1 ? 1 : 2); crashes.fetch_add(1);
            // No locks, destruction, notifications, or cleanup here. Supervisor
            // rolls parameters back and sends listener notifications.
        }
    }
    MemoryBlock control(Generation& g, Command command, const MemoryBlock& payload = {}, int timeoutMs = 30000) {
        if (g.faultReason() || payload.getSize() > controlBytes) throw std::runtime_error("Remote generation unavailable or state exceeds 64 MiB");
        auto& s = *g.mapping.s;
        g.mapping.commitControl(payload.getSize());
        if (payload.getSize()) std::memcpy(g.mapping.control, payload.getData(), payload.getSize());
        s.command = (uint32_t)command; s.controlSize = (uint32_t)payload.getSize(); s.controlError = 0;
        const auto seq = ++g.controlSequence;
        InterlockedExchange64(&s.controlRequest, seq); SetEvent(g.mapping.controlRequest);
        const auto end = ticks() + fromUs(timeoutMs * 1000.0);
        while (read(s.controlComplete) != seq) {
            if (exiting.load()) throw std::runtime_error("Remote plugin is closing");
            if (g.validator) if (auto* source = active.load(); source && source->faultReason())
                throw std::runtime_error("Source plugin faulted while checkpoint validation was pending");
            if (g.faultReason()) throw std::runtime_error("Remote generation was quarantined during control request");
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
        auto g = std::make_unique<Generation>(description, rate, block, number, group && !validator ? group->process() : nullptr, groupRoute.offline || validator);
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
    void prepareGeneration(Generation& g, const BusLayout& layout, double sampleRate, int blockSize) {
        const auto revision = ++g.audioRevision;
        auto audio = std::make_unique<AudioMapping>(g.mapping.name, revision, processingChannels(layout), blockSize, true);
        MemoryOutputStream payload;
        payload.writeInt64((int64)revision);
        payload.writeDouble(sampleRate);
        payload.writeInt(blockSize);
        payload.writeBool(preparedOffline);
        writeLayout(payload, layout);
        control(g, Command::prepare, payload.getMemoryBlock());
        g.audio = std::move(audio);
    }
    void initialise() {
        auto g = launch(1);
        auto metadata = control(*g, Command::describe);
        auto json = JSON::parse(String::fromUTF8((const char*)metadata.getData(), (int)metadata.getSize()));
        midiIn = (bool)json["midiIn"]; midiOut = (bool)json["midiOut"];
        midiEffect = (bool)json["midiEffect"]; tail = (double)json["tail"];
        for (const bool isInput : {true, false}) {
            const auto busData = json[isInput ? "inputBuses" : "outputBuses"];
            auto* buses = busData.getArray();
            if (!buses || buses->size() > maxBuses) throw std::runtime_error("Invalid remote bus metadata");
            auto& properties = initialBuses[isInput];
            for (const auto& bus : *buses) {
                AudioChannelSet layout;
                const auto channelData = bus["channels"];
                if (auto* channels = channelData.getArray())
                    for (const auto& type : *channels) layout.addChannel((AudioChannelSet::ChannelType)(int)type);
                properties.push_back({bus["name"].toString(), layout, (bool)bus["enabled"]});
                if (!addBus(isInput)) throw std::runtime_error("Cannot expose native remote bus");
            }
        }
        preparedLayout = getBusesLayout();
        prepareGeneration(*g, preparedLayout, rate, block);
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
    Recovery snapshotCurrent(Generation& generation) {
        Barrier lock(*this);
        publishParameters(generation);
        return decodeSnapshot(control(generation, Command::snapshot));
    }
    void capture(bool initial = false) {
        // The host policy also covers disabled/suspended nodes that receive no
        // processBlock updates and therefore have a stale local playhead flag.
        if (!initial && recordingActive.load(std::memory_order_acquire)) return;
        auto* g = active.load(); if (!g || g->reaped || g->fault.load()) return;
        auto next = snapshotCurrent(*g);
        // The source is free to continue processing while a second unpublished
        // child validates this exact immutable checkpoint.
        bool knownBlob = false;
        { std::lock_guard lock(recovery->mutex); knownBlob = recovery->accepted && next.state == recovery->cache->state; }
        if (!knownBlob) {
            std::unique_ptr<Generation> validator;
            try {
                validator = launch(generationNumber.load() + 1, true);
                prepareGeneration(*validator, preparedLayout, rate, block);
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
                if (!old->fault.load() && old->faultReason()) markFault(*old, old->faultReason());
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
                    prepareGeneration(*g, preparedLayout, rate, block);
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
            if (!g->reaped && !g->fault.load()) {
                if (const auto reason = g->faultReason()) markFault(*g, reason);
                else if (WaitForSingleObject(g->child->process, 0) == WAIT_OBJECT_0) markFault(*g, 1);
            }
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
    bool isMidiEffect() const override { return midiEffect; }
    double getTailLengthSeconds() const override { return tail; }
    int getNumPrograms() override { return jmax(1, programs.size()); }
    int getCurrentProgram() override { return program.load(); }
    void setCurrentProgram(int n) override { program = n; async([this, n] { { Barrier lock(*this); if (auto* g = active.load(); g && !g->fault.load()) { MemoryOutputStream s; s.writeInt(n); control(*g, Command::program, s.getMemoryBlock()); } } capture(); }); }
    const String getProgramName(int n) override { return programs[n]; }
    void changeProgramName(int, const String&) override {}
    bool hasEditor() const override { return false; } // host opens child editor through openEditor()
    AudioProcessorEditor* createEditor() override { return nullptr; }
    bool canAddBus(bool isInput) const override {
        return (size_t)getBusCount(isInput) < initialBuses[isInput].size();
    }
    bool canApplyBusCountChange(bool isInput, bool adding, BusProperties& out) override {
        if (!adding || !canAddBus(isInput)) return false;
        out = initialBuses[isInput][(size_t)getBusCount(isInput)];
        return true;
    }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override {
        return layout.inputBuses.size() == getBusCount(true) && layout.outputBuses.size() == getBusCount(false)
            && processingChannels(layout) <= maxAudioChannels;
    }
    bool canApplyBusesLayout(const BusesLayout& layout) const override {
        if (!isBusesLayoutSupported(layout)) return false;
        auto& self = *const_cast<Proxy*>(this);
        String error;
        return self.sync([&self, layout] {
            Barrier lock(self);
            auto* g = self.active.load();
            if (!g || g->fault.load()) throw std::runtime_error("Cannot change buses on an unavailable remote plugin");
            self.prepareGeneration(*g, layout, self.rate, self.block);
            self.preparedLayout = layout;
        }, error);
    }
    void prepareToPlay(double r, int b) override {
        if (b > maxFrames || b < 1) throw std::runtime_error("Remote block size exceeds 32768 samples");
        String error;
        const auto offline = isNonRealtime();
        if (!sync([this, r, b, offline] {
            if (rate == r && block == b && preparedOffline == offline) return;
            Barrier lock(*this);
            rate = r; block = b; preparedOffline = offline;
            if (auto* g = active.load(); g && !g->fault.load()) {
                try { prepareGeneration(*g, preparedLayout, r, b); }
                catch (...) { markFault(*g, 3); throw; }
            }
        }, error)) {
            lastError = error; changed();
        } else {
            setRateAndBufferSizeDetails(r, b);
        }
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
    void stageBlock(Generation& g, int frames) {
        g.mapping.s->frames = (uint32_t)frames;
        g.mapping.s->nonRealtime = isNonRealtime();
        auto& s = *g.mapping.s;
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
        publishParameters(g);
    }
    void copyInput(Generation& g, const AudioBuffer<float>& audio) {
        const auto& s = *g.mapping.s;
        const auto inputChannels = jmin((int)s.nativeInputChannels, audio.getNumChannels());
        const auto bytes = s.frames * sizeof(float);
        for (int c = 0; c < inputChannels; ++c)
            std::memcpy(g.audio->channel(c), audio.getReadPointer(c), bytes);
        for (int c = inputChannels; c < g.audio->channels; ++c)
            std::memset(g.audio->channel(c), 0, bytes);
    }
    bool requestAudio(Generation& g, LONG64 seq, int64_t end, bool tolerateLate = false) {
        auto& s = *g.mapping.s;
        const auto submitted = ticks();
        lastBudgetTicks.store(end - submitted, std::memory_order_relaxed);
        lastRequest.store(seq, std::memory_order_relaxed);
        InterlockedExchange64(&s.request, seq);
        SetEvent(g.group ? g.group->mapping.audioRequest.h : g.mapping.request.h);
        const auto spinEnd = std::min(end, ticks() + fromUs(5));
        while (read(s.complete) != seq && ticks() < spinEnd) _mm_pause();
        bool ok = false;
        while (ticks() < end) {
            if (read(s.complete) == seq) { ok = true; break; }
            auto left = end - ticks();
            if (left <= fromUs(150)) { _mm_pause(); continue; }
            LARGE_INTEGER due; due.QuadPart = -std::max<int64_t>(1, (int64_t)(micros(left - fromUs(150)) * 10));
            if (!SetWaitableTimer(g.timer, &due, 0, nullptr, nullptr, FALSE)) break;
            HANDLE handles[]{g.mapping.done.h, g.child->process.h, g.timer.h};
            auto result = WaitForMultipleObjects(3, handles, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0 + 1) { markFault(g, 1); break; }
            if (result == WAIT_FAILED) break;
        }
        const auto elapsed = ticks() - submitted;
        g.measure(elapsed);
        lastWaitTicks.store(elapsed, std::memory_order_relaxed);
        lastEntered.store(read(s.entered), std::memory_order_relaxed);
        lastComplete.store(read(s.complete), std::memory_order_relaxed);
        const auto childStart = read(s.audioStartTick), childFinish = read(s.audioCompleteTick);
        lastChildTicks.store(childFinish >= childStart ? childFinish - childStart : 0, std::memory_order_relaxed);
        lastChildStage.store(read32(s.audioStage), std::memory_order_relaxed);
        if (!ok) {
            const bool exited = WaitForSingleObject(g.child->process, 0) == WAIT_OBJECT_0;
            // A live block that is merely late is not a hang: keep the request pending and let processBlock decide.
            if (tolerateLate && !exited && !g.faultReason()) { g.lateSequence = seq; g.lateSince = submitted; }
            else markFault(g, exited ? 1 : 2);
        }
        return ok && !g.faultReason();
    }
    static constexpr double lateRequestLimitSeconds = 1.0, lateDebtLimitSeconds = 1.0, lateDebtRecovery = 0.25;
    // Count one skipped live block. Occasional late blocks (disk streaming, page faults) recover; a plugin that keeps
    // missing, or one request stuck for a second, is the hang the watchdog exists for.
    void noteLateBlock(Generation& g, double seconds) {
        lateBlocks.fetch_add(1, std::memory_order_relaxed);
        lateDebtSeconds += seconds;
        lateDebtMicros.store((int64_t)(lateDebtSeconds * 1e6), std::memory_order_relaxed);
        const bool stuck = g.lateSequence != 0 && ticks() - g.lateSince > fromUs(lateRequestLimitSeconds * 1e6);
        if (stuck || lateDebtSeconds > lateDebtLimitSeconds)
            markFault(g, WaitForSingleObject(g.child->process, 0) == WAIT_OBJECT_0 ? 1 : 2);
    }
    void carryMidi(const MidiBuffer& midi) {
        for (const auto message : midi) {
            const MidiEvent event{0, (uint32_t)message.numBytes};
            const auto size = (uint32_t)(sizeof(event) + event.bytes);
            if (size > midiBytes - carriedMidiBytes) { carriedMidiDropped.fetch_add(1, std::memory_order_relaxed); continue; }
            std::memcpy(carriedMidi.data() + carriedMidiBytes, &event, sizeof(event));
            std::memcpy(carriedMidi.data() + carriedMidiBytes + sizeof(event), message.data, event.bytes);
            carriedMidiBytes += size;
            carriedMidiEvents.fetch_add(1, std::memory_order_relaxed);
        }
    }
    void processBlock(AudioBuffer<float>& audio, MidiBuffer& midi) override {
        auto fallback = [&] {
            if (description.isInstrument) { audio.clear(); midi.clear(); }
            else for (int c = getMainBusNumOutputChannels(); c < audio.getNumChannels(); ++c)
                audio.clear(c, 0, audio.getNumSamples());
        };
        if (!entered()) { fallback(); return; }
        struct Exit { std::atomic<uint32_t>& b; ~Exit() { b.fetch_sub(2, std::memory_order_release); } } exit{barrier};
        auto* g = active.load(std::memory_order_acquire);
        if (!g || g->reaped || g->faultReason() || (group && group->reloading.load()) || !g->audio
            || audio.getNumSamples() > g->audio->frames) { fallback(); return; }
        if (g->audioOwned.test_and_set(std::memory_order_acquire)) { concurrentCalls.fetch_add(1, std::memory_order_relaxed); fallback(); return; }
        struct AudioExit { std::atomic_flag& flag; ~AudioExit() { flag.clear(std::memory_order_release); } } audioExit{g->audioOwned};
        const auto now = ticks();
        const bool live = !isNonRealtime() && deadline.load(std::memory_order_acquire) != 0;
        const double blockSeconds = audio.getNumSamples() / jmax(1.0, rate);
        if (lateGeneration != g->number) { lateGeneration = g->number; lateDebtSeconds = 0; carriedMidiBytes = 0; }
        if (g->lateSequence != 0) {
            // The child still owns the shared buffers until it completes the late request.
            if (read(g->mapping.s->complete) != g->lateSequence) {
                carryMidi(midi); noteLateBlock(*g, blockSeconds); fallback(); return;
            }
            g->lateSequence = 0;
        }
        // Explicit offline processing (or a host that has never entered a live
        // callback) has no live deadline. An expired live graph budget stays
        // expired for every subsequent proxy, however late it gets here.
        auto end = deadline.load(std::memory_order_acquire);
        if (isNonRealtime() || end == 0) end = now + fromUs(30000000);
        if (end <= now) { carryMidi(midi); fallback(); return; }
        lastEntryBudgetTicks.store(end - now, std::memory_order_relaxed);
        stageBlock(*g, audio.getNumSamples());
        copyInput(*g, audio);
        auto& s = *g->mapping.s;
        s.batchNext = -1;
        const auto carried = carriedMidiBytes;
        if (carried != 0) std::memcpy(s.midi, carriedMidi.data(), carried);
        carriedMidiBytes = 0;
        s.midiSize = carried + packMidi(midi, [&s, carried](uint32_t offset, const void* data, size_t size) {
            std::memcpy(s.midi + carried + offset, data, size);
        }, midiBytes - carried).bytes;
        if (!requestAudio(*g, ++g->sequence, end, live)) {
            if (g->lateSequence != 0) noteLateBlock(*g, blockSeconds);
            fallback(); return;
        }
        lateDebtSeconds = jmax(0.0, lateDebtSeconds - lateDebtRecovery * blockSeconds);
        lateDebtMicros.store((int64_t)(lateDebtSeconds * 1e6), std::memory_order_relaxed);
        const auto bytes = s.frames * sizeof(float);
        const auto outputs = jmin((int)s.nativeOutputChannels, audio.getNumChannels());
        for (int c = 0; c < outputs; ++c)
            std::memcpy(audio.getWritePointer(c), g->audio->channel(c), bytes);
        for (int c = outputs; c < audio.getNumChannels(); ++c)
            audio.clear(c, 0, (int)s.frames);
        const uint8_t* data = s.midiOutput;
        const auto start = s.midiOutputStart, length = s.midiOutputSize;
        if (start < midiBytes && length <= midiBytes) {
            data += start;
            if (length > midiBytes - start) {
                const auto first = midiBytes - start;
                std::memcpy(midiScratch.data(), data, first);
                std::memcpy(midiScratch.data() + first, s.midiOutput, length - first);
                data = midiScratch.data();
            }
            const auto dropped = s.midiOutputDropped + unpackMidi(midi, data, length);
            if (dropped != 0) midiOutputDropped.fetch_add(dropped, std::memory_order_relaxed);
        } else {
            midi.clear();
        }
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
std::unique_ptr<AudioPluginInstance> create(const PluginDescription& d, double rate, int block, String& error, const GroupRoute& route) {
    if (d.pluginFormatName == "VST" && pluginBinaryBits(File(d.fileOrIdentifier)) != 64) {
        error = "Only 64-bit VST2 plugins are supported"; return {};
    }
    if (d.pluginFormatName != "VST3" && d.pluginFormatName != "VST") { error = "Per-instance isolation supports VST2 and VST3 only"; return {}; }
    if (block > maxFrames || block < 1) { error = "Per-instance isolation supports blocks of 1 to 32768 samples"; return {}; }
    try {
        auto p = std::make_unique<Proxy>(d, rate, block, route);
        if (!p->sync([&] { p->initialise(); }, error)) return {};
        p->setRateAndBufferSizeDetails(rate, block);
        p->setLatencySamples(p->reportedLatency.load());
        return p;
    } catch (const std::exception& e) { error = e.what(); return {}; }
}
bool isRemote(AudioPluginInstance* p) { return dynamic_cast<Proxy*>(p) != nullptr; }
bool canBatchTrackPlugin(AudioPluginInstance* instance) {
    const auto* p = dynamic_cast<Proxy*>(instance);
    return p && p->groupRoute.grouping == "track" && !p->description.isInstrument
        && !p->acceptsMidi() && !p->producesMidi() && p->getTotalNumInputChannels() == 2
        && p->getTotalNumOutputChannels() == 2;
}

bool processTrackChain(te::ExternalPlugin* const* chain, size_t size, const te::PluginRenderContext& context) {
    if (size < 2 || size > maxTrackBatch) return false;
    struct Slots {
        std::array<Proxy*, maxTrackBatch> proxies{};
        std::array<Generation*, maxTrackBatch> generations{};
        size_t entered = 0;
        ~Slots() {
            for (size_t i = 0; i < entered; ++i) {
                if (auto* g = generations[i]) g->audioOwned.clear(std::memory_order_release);
                proxies[i]->barrier.fetch_sub(2, std::memory_order_release);
            }
        }
    } slots;
    auto& audio = *context.destBuffer;
    const auto now = ticks();
    auto end = deadline.load(std::memory_order_acquire);
    if (context.isRendering || end == 0) end = now + fromUs(30000000);
    if (end <= now) return false;

    for (size_t i = 0; i < size; ++i) {
        auto* p = dynamic_cast<Proxy*>(chain[i]->getAudioPluginInstance());
        if (!canBatchTrackPlugin(p) || !p->entered()) return false;
        slots.proxies[i] = p;
        ++slots.entered;
        auto* g = p->active.load(std::memory_order_acquire);
        if (!g || !g->group || g->faultReason() || g->reaped || !g->audio
            || g->audio->channels != 2 || g->audio->frames < audio.getNumSamples()
            || g->mapping.s->groupSlot < 0 || p->group->reloading.load()
            || (i && g->group != slots.generations[0]->group)
            || g->audioOwned.test_and_set(std::memory_order_acquire)) return false;
        slots.generations[i] = g;
    }

    for (size_t i = 0; i < size; ++i) {
        auto& g = *slots.generations[i];
        auto& p = *slots.proxies[i];
        chain[i]->setIsolationBatchContext(context);
        p.stageBlock(g, audio.getNumSamples());
        g.mapping.s->midiSize = 0;
        g.mapping.s->batchNext = i + 1 < size ? slots.generations[i + 1]->mapping.s->groupSlot : -1;
        g.mapping.s->batchSequence = ++g.sequence;
    }
    auto& first = *slots.generations[0];
    auto& last = *slots.generations[size - 1];
    slots.proxies[0]->copyInput(first, audio);
    if (slots.proxies[0]->requestAudio(first, first.sequence, end))
        for (int c = 0; c < 2; ++c)
            std::memcpy(audio.getWritePointer(c), last.audio->channel(c), (size_t)audio.getNumSamples() * sizeof(float));
    return true;
}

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
    const auto fault = g ? g->faultReason() : p->cachedFault.load();
    const auto state = p->group && p->group->reloading.load() ? 3
        : fault && p->state.load() == 0 ? (fault == 2 ? 2 : 1) : p->state.load();
    const char* states[]{"running", "crashed", "unresponsive", "loading"};
    Array<var> nativeValues;
    if (g) for (int i = 0; i < jmin(diagnosticParameters, p->getParameters().size()); ++i)
        nativeValues.add(object({{"id", p->getHostedParameter(i)->getParameterID()}, {"name", p->getParameters()[i]->getName(1024)}, {"current", p->getParameters()[i]->getValue()},
            {"host", parameterValue(read(g->mapping.s->parameters[i].hostState))}, {"child", parameterValue(read(g->mapping.s->parameters[i].childState))}, {"observed", value(g->mapping.s->observedParameters[i])}}));
    PROCESS_MEMORY_COUNTERS_EX memory{};
    const bool memoryAvailable = g && GetProcessMemoryInfo(g->child->process,
        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    auto* process = g && g->group ? g->group.get() : nullptr;
    const auto calls = process ? process->calls.load() : g ? g->calls.load() : 0;
    const auto total = process ? process->totalTicks.load() : g ? g->totalTicks.load() : 0;
    const auto maximum = process ? process->maxTicks.load() : g ? g->maxTicks.load() : 0;
    const auto timeouts = process ? process->timeouts.load() : g ? g->timeouts.load() : 0;
    auto group = object({{"id", p->group ? p->group->id : p->groupRoute.instanceId},
        {"key", p->groupRoute.key}, {"pid", (int64)p->cachedPid.load()},
        {"workingSetBytes", memoryAvailable ? var((int64)memory.WorkingSetSize) : var()},
        {"commitBytes", memoryAvailable ? var((int64)memory.PrivateUsage) : var()},
        {"roundTrips", (int64)calls}, {"averageRoundTripUs", calls ? micros(total) / calls : 0.0},
        {"maxRoundTripUs", micros(maximum)}, {"timeouts", (int64)timeouts}});
    return object({{"mode", "per_instance"}, {"grouping", p->group ? p->groupRoute.grouping : "instance"},
        {"group", group}, {"status", states[jlimit(0, 3, state)]}, {"name", p->description.name}, {"version", p->description.version},
        {"generation", (int64)p->generationNumber.load()}, {"crashCount", p->crashes.load()}, {"pid", (int64)p->cachedPid.load()},
        {"latencySamples", p->reportedLatency.load()}, {"editorOpen", p->editorState.load() != 0}, {"mmcssError", p->cachedMmcssError.load()},
        {"nativeInputChannels", g ? (int)g->mapping.s->nativeInputChannels : 0}, {"nativeOutputChannels", g ? (int)g->mapping.s->nativeOutputChannels : 0},
        {"checkpointError", checkpointError},
        {"terminationPending", p->terminationPending.load()}, {"terminationError", (int64)p->terminationError.load()}, {"terminationPid", (int64)p->terminationPid.load()}, {"terminationWait", (int64)p->terminationWait.load()},
        {"lastFault", object({{"pid", (int64)p->lastFaultPid.load()}, {"generation", (int64)p->lastFaultGeneration.load()}, {"exitCode", (int64)p->lastFaultExitCode.load()},
            {"reason", p->lastFaultReason.load() == 1 ? "process_exited" : p->lastFaultReason.load() == 2 ? "deadline_exceeded" : p->lastFaultReason.load() == 3 ? "native_state_rejected" : ""}})},
        {"audioDiagnostics", object({{"request", (int64)p->lastRequest.load()}, {"entered", (int64)p->lastEntered.load()}, {"complete", (int64)p->lastComplete.load()},
            {"parameterEventsDropped", g ? (int64)read(g->mapping.s->parameterEventsDropped) : 0},
            {"midiOutputDropped", (int64)p->midiOutputDropped.load(std::memory_order_relaxed)},
            {"lateBlocks", (int64)p->lateBlocks.load(std::memory_order_relaxed)},
            {"lateDebtMs", p->lateDebtMicros.load(std::memory_order_relaxed) / 1000.0},
            {"carriedMidiEvents", (int64)p->carriedMidiEvents.load(std::memory_order_relaxed)},
            {"carriedMidiDropped", (int64)p->carriedMidiDropped.load(std::memory_order_relaxed)},
            {"parameterEventDispatchDelayMs", p->gestureDispatchDelayMs},
            {"entryBudgetUs", micros(p->lastEntryBudgetTicks.load())}, {"submissionBudgetUs", micros(p->lastBudgetTicks.load())}, {"waitUs", micros(p->lastWaitTicks.load())},
            {"childProcessUs", micros(p->lastChildTicks.load())}, {"concurrentCalls", (int64)p->concurrentCalls.load()}, {"stageAtDeadline", p->lastChildStage.load()},
            {"childStage", g ? (int)read32(g->mapping.s->audioStage) : 0}, {"nativeValues", nativeValues},
            {"currentEntered", g ? (int64)read(g->mapping.s->entered) : 0}, {"currentComplete", g ? (int64)read(g->mapping.s->complete) : 0},
            {"currentChildProcessUs", g && read(g->mapping.s->audioCompleteTick) >= read(g->mapping.s->audioStartTick) ? micros(read(g->mapping.s->audioCompleteTick) - read(g->mapping.s->audioStartTick)) : 0.0},
            {"nativeError", g && read32(g->mapping.s->audioErrorReady) ? String::fromUTF8(g->mapping.s->audioError) : String()}})},
        {"exitCode", (int64)exitCode}, {"reason", p->recoveryFailed.load() ? "recovery_failed" : fault ? (fault == 1 ? "process_exited" : fault == 3 ? "native_state_rejected" : "deadline_exceeded") : ""}, {"automaticReload", false}});
}
bool reloadGroup(AudioPluginInstance& instance, const std::vector<AudioPluginInstance*>& instances, String& error) {
    auto* target = dynamic_cast<Proxy*>(&instance);
    if (!target) { error = "Plugin is not isolated"; return false; }
    if (!target->group) return target->restart(error);
    const auto group = target->group;
    if (std::find(instances.begin(), instances.end(), &instance) == instances.end()) { error = "Plugin group member is unavailable"; return false; }
    if (group->reloading.exchange(true)) { error = "Plugin group is already reloading"; return false; }
    struct Publish {
        ProcessGroup& group;
        ~Publish() { group.reloading.store(false, std::memory_order_release); }
    } publish{*group};

    // Keep every member on its dry/silent fallback until all replacement slots
    // have been prepared and restored. Failed attempts quarantine the candidate.
    if (!group->retire(error)) return false;
    for (auto* instanceToRestore : instances) {
        auto* member = dynamic_cast<Proxy*>(instanceToRestore);
        if (member && member->group == group && !member->restart(error)) {
            String cleanupError;
            group->retire(cleanupError, true);
            if (cleanupError.isNotEmpty()) error += "; " + cleanupError;
            return false;
        }
    }
    return true;
}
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
bool captureCurrentState(AudioPluginInstance& instance, MemoryBlock& bytes, std::vector<float>& parameters, String& error) {
    auto* remote = dynamic_cast<Proxy*>(&instance);
    if (!remote) { error = "Plugin is not isolated"; return false; }
    return remote->sync([&] {
        if (recordingActive.load()) throw std::runtime_error("Stop recording before capturing a sample device");
        auto* generation = remote->active.load();
        if (!generation || generation->reaped || generation->fault.load())
            throw std::runtime_error("Isolated sample device is unavailable");
        // The offline sample worker restores this snapshot independently of recovery.
        auto snapshot = remote->snapshotCurrent(*generation);
        bytes = std::move(snapshot.state);
        parameters = std::move(snapshot.parameters);
    }, error);
}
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
class ChildRuntime;

struct GroupWorker {
    static constexpr size_t capacity = 1024;
    GroupMapping& mapping;
    std::array<std::atomic<ChildRuntime*>, capacity> slots{};
    std::atomic<bool> stopping{false};
    std::atomic<LONG> mmcss{-1};
    std::thread worker;

    explicit GroupWorker(GroupMapping& m);
    ~GroupWorker();
    void add(ChildRuntime&);
    void run();
};

class ChildRuntime final : private AudioProcessorListener, private Timer {
public:
    Mapping mapping;
    AudioPluginFormatManager formats;
    std::unique_ptr<AudioPluginInstance> plugin;
    ChildPlayHead playhead;
    MidiBuffer midi;
    AudioBuffer<float> barrierAudio, processView;
    std::array<float*, maxAudioChannels> channelPointers{};
    std::unique_ptr<AudioMapping> audioMapping;
    uint32_t midiOutputCursor = 0;
    std::atomic<uint64_t> barrierRequest{0}, barrierComplete{0};
    GroupWorker* const worker;
    const bool offline;
    LONG64 lastAudio = 0;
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
    ChildRuntime(const XmlElement& config, GroupWorker* grouped = nullptr)
        : mapping(config.getStringAttribute("mapping").toWideCharPointer(), false), worker(grouped), offline(config.getBoolAttribute("offline")) {
        const ScopedValueSetter<Shared*> diagnostics(childCrashDiagnostics, mapping.s);
        PluginDescription description;
        auto* descriptionXml = config.getChildByName("PLUGIN");
        if (!descriptionXml || !description.loadFromXml(*descriptionXml)) throw std::runtime_error("Invalid remote plugin description");
        formats.addFormat(std::make_unique<VST3PluginFormat>());
        formats.addFormat(std::make_unique<VSTPluginFormat>());
        String error;
        plugin = formats.createPluginInstance(description, mapping.s->sampleRate, mapping.s->blockSize, error);
        if (!plugin) throw std::runtime_error(error.toStdString());
        mapping.s->originalInputChannels = (uint32_t)plugin->getTotalNumInputChannels();
        mapping.s->originalOutputChannels = (uint32_t)plugin->getTotalNumOutputChannels();
        // Native Tracktion instances use the same bus activation policy.
        plugin->enableAllBuses();
        if (plugin->getBusCount(true) > maxBuses || plugin->getBusCount(false) > maxBuses)
            throw std::runtime_error("Plugin exceeds the remote bus count limit");
        allocateScratch(mapping.s->blockSize);
        if (plugin->getParameters().size() > maxParameters) throw std::runtime_error("Plugin exposes more than 32768 parameters");
        for (auto* p : plugin->getParameters()) if (dynamic_cast<HostedAudioProcessorParameter*>(p) == nullptr) throw std::runtime_error("Plugin parameter has no stable native hosted ID");
        mapping.s->parameterCount = (uint32_t)plugin->getParameters().size();
        hostVersions.resize(plugin->getParameters().size());
        plugin->setPlayHead(&playhead); plugin->setRateAndBufferSizeDetails(mapping.s->sampleRate, mapping.s->blockSize);
        plugin->prepareToPlay(mapping.s->sampleRate, mapping.s->blockSize);
        midi.ensureSize(midiBytes);
        plugin->addListener(this); publishAll();
        InterlockedExchange(&mapping.s->latency, plugin->getLatencySamples());
        startTimer(10);
        if (worker) {
            InterlockedExchange(&mapping.s->mmcssError, worker->mmcss.load());
            worker->add(*this);
        } else {
            audio = std::thread([this] { audioLoop(); });
            while (read32(mapping.s->mmcssError) == -1) Sleep(1);
        }
        InterlockedExchange(&mapping.s->ready, 1);
    }
    ~ChildRuntime() override {
        stopTimer();
        InterlockedExchange(&mapping.s->stop, 1); signalAudio();
        while (!audioDone.load()) MessageManager::getInstance()->runDispatchLoopUntil(2);
        if (audio.joinable()) audio.join();
        window.reset();
        if (plugin) { plugin->removeListener(this); plugin->releaseResources(); plugin->setPlayHead(nullptr); }
        plugin.reset();
        InterlockedExchange(&mapping.s->detached, 1);
    }
    void signalAudio() {
        SetEvent(worker ? worker->mapping.audioRequest.h : mapping.request.h);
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
    void allocateScratch(int frames) {
        auto& s = *mapping.s;
        const auto inputs = plugin->getTotalNumInputChannels(), outputs = plugin->getTotalNumOutputChannels();
        const auto channels = jmax(1, inputs, outputs);
        if (channels > maxAudioChannels) throw std::runtime_error("Plugin layout exceeds 256 remote audio channels");
        barrierAudio.setSize(channels, frames);
        // Warm JUCE's pointer table too, including layouts with >32 channels.
        processView.setDataToReferTo(barrierAudio.getArrayOfWritePointers(), channels, frames);
        s.nativeInputChannels = (uint32_t)inputs; s.nativeOutputChannels = (uint32_t)outputs;
    }
    void prepare(const MemoryBlock& payload) {
        MemoryInputStream input(payload, false);
        const auto revision = (uint64_t)input.readInt64();
        const auto rate = input.readDouble();
        const auto block = input.readInt();
        const auto offline = input.readBool();
        if (!std::isfinite(rate) || rate <= 0 || block < 1 || block > maxFrames)
            throw std::runtime_error("Invalid remote preparation settings");
        const auto next = readLayout(input, *plugin);
        auto audio = std::make_unique<AudioMapping>(mapping.name, revision, processingChannels(next), block, false);
        auto& s = *mapping.s;
        const auto current = plugin->getBusesLayout();
        const bool modeChanged = plugin->isNonRealtime() != offline;
        if (current != next) {
            plugin->releaseResources();
            if (!plugin->setBusesLayout(next)) {
                plugin->prepareToPlay(s.sampleRate, s.blockSize);
                throw std::runtime_error("Native plugin rejected the remote bus layout");
            }
        }
        if (modeChanged || current != next || rate != s.sampleRate || block != s.blockSize) {
            plugin->setNonRealtime(offline);
            // Releasing VST3 on rate/block changes can deactivate its MIDI
            // buses. Match Tracktion and re-prepare without a release here.
            plugin->prepareToPlay(rate, block);
            allocateScratch(block);
            s.sampleRate = rate; s.blockSize = block;
            InterlockedExchange(&s.latency, plugin->getLatencySamples());
        }
        audioMapping = std::move(audio);
    }
    bool audioStep() {
        const ScopedValueSetter<Shared*> diagnostics(childCrashDiagnostics, mapping.s);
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
            InterlockedExchange(&mapping.s->audioStage, 2);
            plugin->processBlock(barrierAudio, midi);
            InterlockedExchange(&mapping.s->audioStage, 3);
            playhead.setPosition(saved);
            InterlockedExchange(&mapping.s->latency, plugin->getLatencySamples());
            barrierComplete.store(requestedBarrier, std::memory_order_release);
            SetEvent(mapping.done);
            return true;
        }
        const auto seq = read(mapping.s->request);
        if (seq == lastAudio) return false;
        processAudio(seq, true);
        return true;
    }
    void processAudio(LONG64 seq, bool publish) {
        const ScopedValueSetter<Shared*> diagnostics(childCrashDiagnostics, mapping.s);
        auto& s = *mapping.s;
        if (!audioMapping || s.frames > (uint32_t)audioMapping->frames)
            throw std::runtime_error("Remote request exceeds the prepared slot");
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
        for (int c = 0; c < audioMapping->channels; ++c)
            channelPointers[c] = audioMapping->channel(c);
        processView.setDataToReferTo(channelPointers.data(), audioMapping->channels, (int)s.frames);
        InterlockedExchange(&s.audioStage, 50);
        unpackMidi(midi, s.midi, s.midiSize);
        InterlockedExchange(&s.audioStage, 60);
        plugin->processBlock(processView, midi);
        InterlockedExchange(&s.audioStage, 70);
        const auto output = packMidi(midi, [this, &s](uint32_t offset, const void* data, size_t size) {
            writeMidiRing(s.midiOutput, midiOutputCursor + offset, data, size);
        });
        s.midiOutputStart = midiOutputCursor;
        s.midiOutputSize = output.bytes;
        s.midiOutputDropped = output.dropped;
        midiOutputCursor = (midiOutputCursor + output.bytes) % midiBytes;
        InterlockedExchange(&s.latency, plugin->getLatencySamples());
        InterlockedExchange(&s.audioStage, 80);
        InterlockedExchange64(&s.audioCompleteTick, ticks());
        lastAudio = seq;
        if (publish) completeAudio(seq);
    }
    void completeAudio(LONG64 seq) {
        InterlockedExchange64(&mapping.s->complete, seq);
        SetEvent(mapping.done);
        InterlockedExchange(&mapping.s->audioStage, 90);
    }
    void audioLoop() {
        ScopedNoDenormals noDenormals;
        std::optional<Mmcss> registration;
        if (!offline) registration.emplace();
        InterlockedExchange(&mapping.s->mmcssError, registration ? registration->error : 0);
        try {
            while (!read32(mapping.s->stop)) {
                if (audioStep()) continue;
                const auto spinEnd = ticks() + fromUs(5);
                while (read(mapping.s->request) == lastAudio && ticks() < spinEnd) _mm_pause();
                if (read(mapping.s->request) == lastAudio) WaitForSingleObject(mapping.request, 100);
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
        auto describeBuses = [this](bool isInput) {
            Array<var> buses;
            for (int i = 0; i < plugin->getBusCount(isInput); ++i) {
                auto* bus = plugin->getBus(isInput, i);
                Array<var> channels;
                for (const auto type : bus->getLastEnabledLayout().getChannelTypes()) channels.add((int)type);
                buses.add(object({{"name", bus->getName()}, {"channels", channels}, {"enabled", bus->isEnabled()}}));
            }
            return buses;
        };
        auto text = JSON::toString(object({{"parameters", parameters}, {"programs", names},
            {"midiIn", plugin->acceptsMidi()}, {"midiOut", plugin->producesMidi()}, {"midiEffect", plugin->isMidiEffect()},
            {"inputBuses", describeBuses(true)}, {"outputBuses", describeBuses(false)}, {"tail", plugin->getTailLengthSeconds()}}), true);
        return MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
    }
    void processBarrier() {
        // VST3 controllers may defer edits until processBlock transfers them to
        // the component. Excluding in-flight callbacks alone is insufficient.
        // Run the barrier on the sole MMCSS audio worker, using preallocated
        // silence and no MIDI; the parent has already paused this proxy.
        const auto request = barrierRequest.fetch_add(1, std::memory_order_release) + 1;
        signalAudio();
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
        const ScopedValueSetter<Shared*> diagnostics(childCrashDiagnostics, mapping.s);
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
                case Command::prepare: prepare(input); break;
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
        mapping.commitControl(response.getSize());
        if (response.getSize()) std::memcpy(mapping.control, response.getData(), response.getSize());
        s.responseSize = (uint32_t)response.getSize(); InterlockedExchange64(&s.controlComplete, seq); lastControl = seq; SetEvent(mapping.controlDone);
    }
};
GroupWorker::GroupWorker(GroupMapping& m) : mapping(m), worker([this] { run(); }) {
    while (mmcss.load() == -1) Sleep(1);
}

GroupWorker::~GroupWorker() {
    stopping = true;
    SetEvent(mapping.audioRequest);
    worker.join();
}

void GroupWorker::add(ChildRuntime& runtime) {
    for (size_t i = 0; i < slots.size(); ++i) {
        auto* empty = static_cast<ChildRuntime*>(nullptr);
        runtime.mapping.s->groupSlot = (int32_t)i;
        if (slots[i].compare_exchange_strong(empty, &runtime)) return;
    }
    throw std::runtime_error("Plugin group has reached its 1024-instance capacity");
}

void GroupWorker::run() {
    ScopedNoDenormals noDenormals;
    std::optional<Mmcss> registration;
    if (!mapping.mailbox->offline) registration.emplace();
    mmcss = registration ? (LONG)registration->error : 0;
    while (!stopping.load()) {
        bool worked = false;
        for (auto& slot : slots) {
            auto* runtime = slot.load(std::memory_order_acquire);
            if (!runtime) continue;
            if (read32(runtime->mapping.s->stop)) {
                slot.store(nullptr, std::memory_order_release);
                runtime->audioDone.store(true, std::memory_order_release);
                continue;
            }
            try {
                auto& firstState = *runtime->mapping.s;
                const auto seq = read(firstState.request);
                if (seq == runtime->lastAudio || firstState.batchNext < 0) {
                    worked |= runtime->audioStep();
                    continue;
                }
                // Publish the head's completion only when the entire chain has
                // returned. Until then the parent still owns its original input.
                const auto frames = firstState.frames;
                auto* stage = runtime;
                stage->processAudio(seq, false);
                size_t chainSize = 1;
                while (const int next = stage->mapping.s->batchNext + 1) {
                    if (next < 1 || (size_t)next > slots.size() || ++chainSize > maxTrackBatch)
                        throw std::runtime_error("Invalid remote track chain");
                    auto* following = slots[(size_t)next - 1].load(std::memory_order_acquire);
                    if (!following || !following->audioMapping || following->mapping.s->frames != frames)
                        throw std::runtime_error("Remote track chain slot unavailable");
                    float* outputs[] { stage->audioMapping->channel(0), stage->audioMapping->channel(1) };
                    AudioBuffer<float> output(outputs, 2, (int)frames);
                    te::zeroDenormalisedValuesIfNeeded(output);
                    for (int c = 0; c < 2; ++c)
                        std::memcpy(following->audioMapping->channel(c), outputs[c], frames * sizeof(float));
                    const auto batchSeq = following->mapping.s->batchSequence;
                    InterlockedExchange64(&following->mapping.s->request, batchSeq);
                    following->processAudio(batchSeq, true);
                    stage = following;
                }
                runtime->completeAudio(seq);
                worked = true;
            } catch (...) { ExitProcess(3); }
        }
        if (!worked) WaitForSingleObject(mapping.audioRequest, 100);
    }
}

void reportChildLoadError(const XmlElement& config, const char* error) {
    Mapping mapping(config.getStringAttribute("mapping").toWideCharPointer(), false);
    const auto bytes = jmin(std::strlen(error), controlBytes - 1);
    mapping.commitControl(bytes + 1);
    std::memcpy(mapping.control, error, bytes);
    mapping.control[bytes] = 0;
    InterlockedExchange(&mapping.s->ready, -1);
    InterlockedExchange(&mapping.s->detached, 1);
}

int runGroupedChild(const String& name) {
    GroupMapping mapping(name.toWideCharPointer(), false);
    GroupWorker worker(mapping);
    std::vector<std::unique_ptr<ChildRuntime>> instances;
    auto& box = *mapping.mailbox;
    LONG64 last = 0;
    for (;;) {
        const auto next = read(box.request);
        if (next != last) {
            auto config = XmlDocument::parse(File(String(box.config)));
            if (!config) return 2;
            try { instances.emplace_back(std::make_unique<ChildRuntime>(*config, &worker)); }
            catch (const std::exception& e) { reportChildLoadError(*config, e.what()); }
            last = next;
            InterlockedExchange64(&box.complete, next);
        }
        for (auto i = instances.begin(); i != instances.end();) {
            if (read32((*i)->mapping.s->stop)) i = instances.erase(i);
            else { (*i)->service(); ++i; }
        }
        MessageManager::getInstance()->runDispatchLoopUntil(1);
    }
}

}

int runChild(const StringArray& args) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(childExceptionFilter);
    if (args.size() == 3 && args[1] == "--remote-group") {
        try { return runGroupedChild(args[2]); }
        catch (...) { return 3; }
    }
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
            reportChildLoadError(*config, e.what());
            Sleep(100);
        } catch (...) {}
        return 3;
    }
}
}
