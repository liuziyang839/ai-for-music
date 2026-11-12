#include "MessageThreadDiagnostics.h"
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#define NOMINMAX
#include <windows.h>

namespace afm {
namespace {
juce::uint64 cycles() noexcept {
    ULONG64 value = 0;
    QueryThreadCycleTime(GetCurrentThread(), &value);
    return value;
}
template<size_t N> void label(std::array<char, N>& target, const char* source) noexcept {
    if (!source) source = "";
    const auto size = std::min(N - 1, std::strlen(source));
    std::memcpy(target.data(), source, size);
    target[size] = 0;
}
}
struct MessageThreadDiagnostics::State {
    struct Record {
        std::array<char, 64> source{};
        std::array<char, 192> detail{};
        juce::int64 begin = 0, end = 0;
        juce::uint64 beginCycles = 0, endCycles = 0;
        int depth = 0;
    };
    std::array<Record, 128> stack{};
    int depth = 0;
    std::array<Record, 16384> records{};
    juce::AbstractFifo queue{(int)records.size()};
    std::atomic<juce::int64> dropped{0};
    const juce::Thread::ThreadID thread = juce::Thread::getCurrentThreadId();
    const juce::File directory;
    explicit State(const juce::File& folder) : directory(folder) {}
    void publish(const Record& record) noexcept {
        if (queue.getFreeSpace() == 0) { ++dropped; return; }
        queue.write(1).forEach([&](int index) { records[(size_t)index] = record; });
    }
};
MessageThreadDiagnostics* MessageThreadDiagnostics::active = nullptr;
std::unique_ptr<MessageThreadDiagnostics> MessageThreadDiagnostics::create(const juce::File& workspace) {
    const auto setting = juce::SystemStats::getEnvironmentVariable("AFM_MESSAGE_THREAD_TRACE", {}).trim();
    if (setting.isEmpty() || setting == "0") return {};
    const auto folder = setting == "1" ? workspace.getChildFile(".runtime/message-thread")
        : workspace.getChildFile(setting);
    return std::unique_ptr<MessageThreadDiagnostics>(new MessageThreadDiagnostics(folder));
}
MessageThreadDiagnostics::MessageThreadDiagnostics(const juce::File& folder)
    : Thread("AFM message diagnostic writer"), state(std::make_unique<State>(folder)) {
    folder.createDirectory();
    active = this;
    juce::MessageManager::taskObserver.store(&observe, std::memory_order_release);
    startThread();
}
MessageThreadDiagnostics::~MessageThreadDiagnostics() {
    juce::MessageManager::taskObserver.store(nullptr, std::memory_order_release);
    active = nullptr;
    signalThreadShouldExit(); notify();
    stopThread(-1);
}
void MessageThreadDiagnostics::observe(bool begin, const char* source, const char* detail) noexcept {
    if (!juce::MessageManager::existsAndIsCurrentThread()) return;
    auto* monitor = active;
    if (!monitor || monitor->state->thread != juce::Thread::getCurrentThreadId()) return;
    auto& s = *monitor->state;
    if (begin) {
        const int depth = s.depth++;
        if (depth >= (int)s.stack.size()) { ++s.dropped; return; }
        auto& record = s.stack[(size_t)depth];
        label(record.source, source); label(record.detail, detail);
        record.depth = depth; record.begin = juce::Time::getHighResolutionTicks();
        record.beginCycles = cycles();
    } else if (s.depth > 0) {
        const int depth = --s.depth;
        if (depth >= (int)s.stack.size()) return;
        auto& record = s.stack[(size_t)depth];
        record.end = juce::Time::getHighResolutionTicks(); record.endCycles = cycles();
        s.publish(record);
    }
}
void MessageThreadDiagnostics::dispatchWait(juce::int64 queued, const char* method) noexcept {
    if (!active || !queued) return;
    auto& s = *active->state;
    if (s.thread != juce::Thread::getCurrentThreadId()) return;
    State::Record record;
    label(record.source, "control.dispatch_wait"); label(record.detail, method);
    record.begin = queued; record.end = juce::Time::getHighResolutionTicks();
    record.depth = s.depth;
    s.publish(record);
}
void MessageThreadDiagnostics::run() {
    const auto prefix = juce::String((int)GetCurrentProcessId());
    std::ofstream stream(state->directory.getChildFile(prefix + ".jsonl").getFullPathName().toWideCharPointer(),
                         std::ios::binary | std::ios::app);
    if (!stream) return;
    const auto frequency = juce::Time::getHighResolutionTicksPerSecond();
    const auto write = [&](const juce::var& data) {
        const auto json = juce::JSON::toString(data, true);
        stream.write(json.toRawUTF8(), (std::streamsize)json.getNumBytesAsUTF8());
        stream.put('\n');
    };
    auto* header = new juce::DynamicObject();
    header->setProperty("type", "message-thread-trace");
    header->setProperty("pid", (int)GetCurrentProcessId());
    header->setProperty("ticksPerSecond", frequency);
    write(juce::var(header));
    struct Totals { juce::int64 count = 0, slow = 0; double maximum = 0, total = 0; };
    std::map<std::pair<juce::String, juce::String>, Totals> totals;
    auto nextSummary = juce::Time::getMillisecondCounterHiRes();
    do {
        state->queue.read(state->queue.getNumReady()).forEach([&](int index) {
            const auto& r = state->records[(size_t)index];
            const double micros = (r.end - r.begin) * 1.e6 / frequency;
            auto& total = totals[{r.source.data(), r.detail.data()}];
            ++total.count; total.total += micros; total.maximum = std::max(total.maximum, micros);
            if (micros <= 5000) return;
            ++total.slow;
            auto* data = new juce::DynamicObject();
            data->setProperty("source", r.source.data()); data->setProperty("detail", r.detail.data());
            data->setProperty("beginTicks", r.begin); data->setProperty("endTicks", r.end);
            data->setProperty("ticksPerSecond", frequency); data->setProperty("wallMicros", micros);
            data->setProperty("threadCycles", (juce::int64)(r.endCycles - r.beginCycles));
            data->setProperty("depth", r.depth);
            write(juce::var(data));
        });
        // Publish to the OS cache without FlushFileBuffers. Diagnostics must not
        // manufacture storage-barrier stalls in the operation being observed.
        stream.flush();
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (now >= nextSummary || threadShouldExit()) {
            juce::Array<juce::var> rows;
            for (const auto& [key, total] : totals) {
                auto* row = new juce::DynamicObject();
                row->setProperty("source", key.first); row->setProperty("detail", key.second);
                row->setProperty("count", total.count); row->setProperty("over5ms", total.slow);
                row->setProperty("maxMicros", total.maximum); row->setProperty("totalMicros", total.total);
                rows.add(juce::var(row));
            }
            auto* summary = new juce::DynamicObject();
            summary->setProperty("pid", (int)GetCurrentProcessId());
            summary->setProperty("ticksPerSecond", frequency); summary->setProperty("tasks", rows);
            summary->setProperty("dropped", state->dropped.load());
            summary->setProperty("thresholdMicros", 5000);
            juce::TemporaryFile file(state->directory.getChildFile(prefix + ".summary.json"));
            const auto json = juce::JSON::toString(juce::var(summary), true);
            bool written = false;
            {
                std::ofstream output(file.getFile().getFullPathName().toWideCharPointer(), std::ios::binary);
                output.write(json.toRawUTF8(), (std::streamsize)json.getNumBytesAsUTF8());
                output.close(); written = !output.fail();
            }
            if (written) file.overwriteTargetFileWithTemporary();
            nextSummary = now + 250;
        }
        if (!threadShouldExit()) wait(20);
    } while (!threadShouldExit() || state->queue.getNumReady() != 0);
}
}
