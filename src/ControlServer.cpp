#include "ControlServer.h"
#include "MessageThreadDiagnostics.h"

namespace afm {
using namespace juce;
ControlServer::ControlServer(Session& s) : Thread("AI local control"), session(s),
    endpoint(s.root.getChildFile(".runtime/session.json")), token(Uuid().toString() + Uuid().toString()) {
    listening = listener.createListener(0, "127.0.0.1");
    session.aiEndpoint = listening;
    if (listening) {
        require(endpoint.replaceWithText(JSON::toString(object({{"host", "127.0.0.1"},
            {"port", listener.getBoundPort()}, {"token", token}, {"protocol", 1}}), true)), "Cannot publish AI endpoint");
        startThread();
    }
}
ControlServer::~ControlServer() {
    session.aiEndpoint = false;
    alive->store(false);
    signalThreadShouldExit(); listener.close(); stopThread(4000);
    if (JSON::parse(endpoint.loadFileAsString())["token"].toString() == token) endpoint.deleteFile();
}
void ControlServer::run() {
    juce::int64 previousCloseBegin = 0, previousCloseEnd = 0;
    const bool controlTiming = SystemStats::getEnvironmentVariable("AFM_CONTROL_TIMING", {}) == "1";
    while (!threadShouldExit()) {
        if (listener.waitUntilReady(true, 200) <= 0) continue;
        const bool tracing = controlTiming || MessageManager::taskObserver.load() != nullptr;
        const auto readyTicks = tracing ? Time::getHighResolutionTicks() : 0;
        std::unique_ptr<StreamingSocket> client(listener.waitForNextConnection());
        if (!client) continue;
        const auto acceptedTicks = tracing ? Time::getHighResolutionTicks() : 0;
        MemoryBlock bytes;
        auto deadline = Time::getMillisecondCounterHiRes() + 5000.0;
        bool complete = false;
        // A valid 10000-point automation curve with full-precision beats and
        // values can exceed 512 KiB. Keep a bounded envelope large enough for it.
        while (!threadShouldExit() && bytes.getSize() < 2 * 1024 * 1024 && Time::getMillisecondCounterHiRes() < deadline) {
            const auto readyToRead = client->waitUntilReady(true, 100);
            if (readyToRead < 0) break;
            if (readyToRead == 0) continue;
            char block[4096]; const int n = client->read(block, sizeof(block), false);
            if (n <= 0) break;
            bytes.append(block, (size_t)n);
            if (std::memchr(block, '\n', (size_t)n)) { complete = true; break; }
        }
        if (!complete || threadShouldExit()) continue;
        const auto readTicks = tracing ? Time::getHighResolutionTicks() : 0;
        juce::int64 queuedTicks = 0, startedTicks = 0, finishedTicks = 0;
        auto input = String::fromUTF8(static_cast<const char*>(bytes.getData()), (int)bytes.getSize()).upToFirstOccurrenceOf("\n", false, false);
        auto envelope = JSON::parse(input);
        var response;
        if (!envelope.isObject() || envelope["token"].toString() != token) {
            response = object({{"ok", false}, {"error", "Unauthorized request"}});
        } else {
            struct Pending {
                WaitableEvent done; var result; std::atomic<bool> cancelled{false};
                juce::int64 startedTicks = 0, finishedTicks = 0;
            };
            auto pending = std::make_shared<Pending>();
            auto guard = alive;
            auto* model = &session;
            // A remote control wait pumps JUCE messages while the Session owns
            // its edit/processor transaction. Keep TCP requests pending until idle
            // instead of turning ordinary sequential calls into transient errors.
            auto dispatch = std::make_shared<std::function<void()>>();
            const std::weak_ptr<std::function<void()>> weakDispatch = dispatch;
            const auto queued = tracing ? Time::getHighResolutionTicks() : 0;
            queuedTicks = queued;
            *dispatch = [guard, model, envelope, pending, weakDispatch, queued, retryDelay = 5]() mutable {
                if (!guard->load() || pending->cancelled.load()) { pending->done.signal(); return; }
                if (model->isRequestActive()) {
                    const int delay = retryDelay;
                    retryDelay = std::min(50, retryDelay * 2);
                    if (auto retry = weakDispatch.lock())
                        Timer::callAfterDelay(delay, [retry] { (*retry)(); });
                    return;
                }
                const auto method = envelope["method"].toString();
                MessageThreadDiagnostics::dispatchWait(queued, method.toRawUTF8());
                const MessageThreadTask task("control.request", method.toRawUTF8());
                pending->startedTicks = queued ? Time::getHighResolutionTicks() : 0;
                pending->result = model->request(envelope, Session::Source::ai);
                pending->finishedTicks = queued ? Time::getHighResolutionTicks() : 0;
                pending->done.signal();
            };
            MessageManager::callAsync([dispatch] { (*dispatch)(); });
            bool finished = false;
            deadline = Time::getMillisecondCounterHiRes() + 30000;
            while (!threadShouldExit() && Time::getMillisecondCounterHiRes() < deadline)
                if (pending->done.wait(100)) { finished = true; break; }
            if (threadShouldExit()) { pending->cancelled.store(true); break; }
            if (finished) {
                response = pending->result;
                startedTicks = pending->startedTicks; finishedTicks = pending->finishedTicks;
            }
            else {
                pending->cancelled.store(true);
                response = object({{"ok", false}, {"error", "Request timed out; retry with the same request ID to resolve outcome"}});
            }
        }
        if (tracing && response.isObject()) {
            // Never mutate the message thread's cached response from this thread.
            response = var(response.getDynamicObject()->clone().release());
            response.getDynamicObject()->setProperty("controlTiming", object({
                {"ticksPerSecond", Time::getHighResolutionTicksPerSecond()},
                {"socketReadyTicks", readyTicks}, {"acceptedTicks", acceptedTicks},
                {"readTicks", readTicks}, {"queuedTicks", queuedTicks},
                {"startedTicks", startedTicks}, {"finishedTicks", finishedTicks},
                {"replyReadyTicks", Time::getHighResolutionTicks()},
                {"previousCloseBeginTicks", previousCloseBegin}, {"previousCloseEndTicks", previousCloseEnd}}));
        }
        auto output = JSON::toString(response, true) + "\n";
        const auto* data = output.toRawUTF8();
        int offset = 0, size = (int)output.getNumBytesAsUTF8();
        while (offset < size && !threadShouldExit()) {
            if (client->waitUntilReady(false, 500) <= 0) break;
            int n = client->write(data + offset, size - offset);
            if (n <= 0) break;
            offset += n;
        }
        previousCloseBegin = tracing ? Time::getHighResolutionTicks() : 0;
        client.reset();
        previousCloseEnd = tracing ? Time::getHighResolutionTicks() : 0;
    }
}
}
