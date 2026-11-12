#pragma once
#include <juce_events/juce_events.h>
#include <memory>

namespace afm {
// Disabled unless AFM_MESSAGE_THREAD_TRACE names a directory (or is "1", for
// workspace/.runtime/message-thread). No file I/O on the observed thread.
class MessageThreadDiagnostics final : private juce::Thread {
public:
    static std::unique_ptr<MessageThreadDiagnostics> create(const juce::File& workspace);
    ~MessageThreadDiagnostics() override;
    static void dispatchWait(juce::int64 queued, const char* method) noexcept;
private:
    struct State;
    explicit MessageThreadDiagnostics(const juce::File&);
    void run() override;
    static void observe(bool begin, const char* source, const char* detail) noexcept;
    std::unique_ptr<State> state;
    static MessageThreadDiagnostics* active;
};
using MessageThreadTask = juce::MessageManager::ScopedTaskObservation;
}
