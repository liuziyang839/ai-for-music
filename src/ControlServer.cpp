#include "ControlServer.h"
#include "MessageThreadDiagnostics.h"
#include <charconv>
#include <cmath>
#include <cstring>

namespace afm {
using namespace juce;
namespace {
void writeJsonString(MemoryOutputStream& out, const char* utf8) {
    out.writeByte('"');
    if (utf8 != nullptr) {
        const char* runStart = utf8;
        const char* p = utf8;
        while (*p != '\0') {
            const auto ch = static_cast<unsigned char>(*p);
            if (ch >= 0x20 && ch != '"' && ch != '\\') {
                ++p;
                continue;
            }
            if (p > runStart)
                out.write(runStart, static_cast<size_t>(p - runStart));
            switch (ch) {
                case '"':  out.write("\\\"", 2); break;
                case '\\': out.write("\\\\", 2); break;
                case '\b': out.write("\\b", 2);  break;
                case '\f': out.write("\\f", 2);  break;
                case '\n': out.write("\\n", 2);  break;
                case '\r': out.write("\\r", 2);  break;
                case '\t': out.write("\\t", 2);  break;
                default: {
                    static constexpr char hex[] = "0123456789abcdef";
                    const char esc[6] = {'\\', 'u', '0', '0', hex[(ch >> 4) & 0x0f], hex[ch & 0x0f]};
                    out.write(esc, 6);
                    break;
                }
            }
            ++p;
            runStart = p;
        }
        if (p > runStart)
            out.write(runStart, static_cast<size_t>(p - runStart));
    }
    out.writeByte('"');
}

void writeJsonCompact(MemoryOutputStream& out, const var& v) {
    if (v.isVoid() || v.isUndefined()) {
        out.write("null", 4);
    } else if (v.isBool()) {
        if (static_cast<bool>(v)) out.write("true", 4);
        else out.write("false", 5);
    } else if (v.isInt()) {
        char buf[32];
        const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), static_cast<int>(v));
        if (ec == std::errc{}) out.write(buf, static_cast<size_t>(ptr - buf));
        else JSON::writeToStream(out, v, JSON::FormatOptions().withSpacing(JSON::Spacing::none));
    } else if (v.isInt64()) {
        char buf[32];
        const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), static_cast<int64>(v));
        if (ec == std::errc{}) out.write(buf, static_cast<size_t>(ptr - buf));
        else JSON::writeToStream(out, v, JSON::FormatOptions().withSpacing(JSON::Spacing::none));
    } else if (v.isDouble()) {
        JSON::writeToStream(out, v, JSON::FormatOptions().withSpacing(JSON::Spacing::none));
    } else if (v.isString()) {
        writeJsonString(out, v.toString().toRawUTF8());
    } else if (v.isArray()) {
        out.writeByte('[');
        const auto& arr = *v.getArray();
        const int n = arr.size();
        for (int i = 0; i < n; ++i) {
            if (i > 0) out.writeByte(',');
            writeJsonCompact(out, arr.getReference(i));
        }
        out.writeByte(']');
    } else if (v.isObject()) {
        if (const auto* obj = v.getDynamicObject()) {
            out.writeByte('{');
            const auto& props = obj->getProperties();
            const int n = props.size();
            for (int i = 0; i < n; ++i) {
                if (i > 0) out.writeByte(',');
                writeJsonString(out, props.getName(i).getCharPointer().getAddress());
                out.writeByte(':');
                writeJsonCompact(out, props.getValueAt(i));
            }
            out.writeByte('}');
        } else {
            out.write("null", 4);
        }
    } else {
        JSON::writeToStream(out, v, JSON::FormatOptions().withSpacing(JSON::Spacing::none));
    }
}
} // namespace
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
        MemoryOutputStream output(4096);
        writeJsonCompact(output, response);
        output.writeByte('\n');
        const auto* data = static_cast<const char*>(output.getData());
        int offset = 0, size = static_cast<int>(output.getDataSize());
        while (offset < size && !threadShouldExit()) {
            if (client->waitUntilReady(false, 500) <= 0) break;
            int n = client->write(data + offset, size - offset);
            if (n <= 0) break;
            offset += n;
        }
        previousCloseBegin = tracing ? Time::getHighResolutionTicks() : 0;
        client.reset();
        previousCloseEnd = tracing ? Time::getHighResolutionTicks() : 0;
        if (envelope["method"].toString() == "app.quit" && (bool)response["ok"]) {
            auto guard = alive;
            MessageManager::callAsync([guard, model = &session] {
                if (guard->load() && model->onQuitConfirmed) model->onQuitConfirmed();
            });
        }
    }
}
}
